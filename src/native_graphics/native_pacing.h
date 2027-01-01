#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <stdexcept>

namespace edf::native {
// CPU bookkeeping shared by the legacy swap-completion callback and vblank
// handler. Integration supplies native clock ticks/phase, never GPU registers.
// A true return requests acknowledgement of the pending swap; callers own the
// writeback and must apply it at the corresponding native completion boundary.
struct NativeSwapPacingState {
  uint32_t ticks=0,acknowledged=0,pending=0,callbacks=0;
  // Render acceptance without a synthetic refresh wait. GPU completion is
  // checked separately by the caller and must never be inferred from this.
  bool CompleteUnpaced(uint32_t interval) {
    if(interval<1 || interval>3) throw std::invalid_argument("invalid native swap interval");
    ++callbacks; pending=0; acknowledged=ticks;
    return true;
  }
  // Native presentation has no Xbox raster phase. Once the renderer grants
  // a presentation credit and the requested interval has elapsed, acknowledge
  // acceptance without another synthetic vblank. This does not acknowledge a
  // guest resource fence. Display VSync belongs to the DXGI presenter.
  bool CompleteNative(uint32_t interval) {
    if(interval<1 || interval>3) throw std::invalid_argument("invalid native swap interval");
    ++callbacks;
    pending=interval-ticks+acknowledged;
    if(static_cast<int32_t>(pending)>0) return false;
    pending=0;
    acknowledged=ticks;
    return true;
  }
  bool Complete(uint32_t argument,uint32_t phase_percent) {
    if(!phase_percent || phase_percent>100)
      throw std::invalid_argument("invalid native swap phase");
    ++callbacks;
    pending=(argument>>16)-ticks+acknowledged;
    if(static_cast<int32_t>(pending)>0) return false;
    if(phase_percent>(argument&0xffff)) { pending=1; return false; }
    acknowledged=ticks;
    return true;
  }
  bool Advance(uint64_t elapsed_ticks) {
    const auto previous=ticks;
    ticks+=static_cast<uint32_t>(elapsed_ticks);
    if(static_cast<int32_t>(pending)<=0 || !elapsed_ticks) return false;
    if(elapsed_ticks<pending) { pending-=static_cast<uint32_t>(elapsed_ticks); return false; }
    // Catch-up acknowledges on the tick that reaches zero, not the last tick
    // sampled after a long pause. Match repeated individual CPU tick updates.
    acknowledged=previous+pending;
    pending=0;
    return true;
  }
};
// Engine heartbeat, independent of display refresh and GPU interrupts. The
// retail simulation is fixed-step; a 120 Hz handheld panel must not double it.
class NativePacingClock {
 public:
  using Clock = std::chrono::steady_clock;
  void Reset(Clock::time_point now, uint64_t baseline) {
    epoch_ = now;
    baseline_ = baseline;
    initialized_ = true;
  }
  // Ticks per second: 60 is retail and uses the exact integer path below. Any other
  // rate (the console's "timescale") rebases at `now`, so the tick count stays continuous
  // and the sub-tick fraction carries over.
  void SetRate(Clock::time_point now, double ticks_per_second) {
    if (!(ticks_per_second > 0) || ticks_per_second == rate_) return;
    if (!initialized_) { rate_ = ticks_per_second; return; }
    const uint64_t tick = Sample(now);
    const double fraction = Fraction(now);
    rate_ = ticks_per_second;
    epoch_ = now - std::chrono::nanoseconds(int64_t(fraction * 1e9 / rate_));
    baseline_ = tick;
  }
  double rate() const { return rate_; }
  uint64_t Sample(Clock::time_point now) const {
    if (!initialized_) throw std::logic_error("native pacing clock not initialized");
    if (now < epoch_) throw std::logic_error("native pacing clock moved backwards");
    const auto ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now - epoch_).count());
    if (rate_ != 60.0) return baseline_ + uint64_t(double(ns) * rate_ / 1e9);
    // Split before multiplying: exact 60 Hz boundaries, no rounded-period drift.
    return baseline_ + (ns / 1000000000) * 60 + (ns % 1000000000) * 60 / 1000000000;
  }
  // Smallest wait to the requested tick on the same timeline as Sample().
  // A long time scale or an unexpected divisor must still let the caller
  // recheck its state. Typical calls wait one tick, or less.
  std::chrono::nanoseconds Until(Clock::time_point now, uint64_t target) const {
    using ns = std::chrono::nanoseconds;
    const uint64_t tick = Sample(now);
    if (tick >= target) return ns::zero();
    constexpr int64_t max_wait = 50000000;
    const uint64_t elapsed = std::chrono::duration_cast<ns>(now - epoch_).count();
    if (rate_ == 60.0) {
      if (target - tick > 3) return ns(max_wait);
      const uint64_t phase = ((elapsed % 1000000000) * 60) % 1000000000;
      return ns(((target - tick) * 1000000000 - phase + 59) / 60);
    }
    const double wait = (double(target - tick) - ScaledFraction(elapsed)) * 1e9 / rate_;
    return ns(wait >= max_wait ? max_wait : int64_t(wait) + 1);
  }
  uint32_t PhasePercent(Clock::time_point now) const {
    (void)Sample(now); // Same initialization/backwards-time contract.
    const auto ns=static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now-epoch_).count());
    if (rate_ != 60.0) return uint32_t(ScaledFraction(ns)*100.0)+1;
    return uint32_t(((ns%1000000000)*60%1000000000)/10000000)+1;
  }
  float Fraction(Clock::time_point now) const {
    (void)Sample(now);
    const auto ns=static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(now-epoch_).count());
    if (rate_ != 60.0) return float(ScaledFraction(ns));
    return float(double((ns%1000000000)*60%1000000000)/1000000000.0);
  }
 private:
  double ScaledFraction(uint64_t ns) const {
    const double ticks = double(ns) * rate_ / 1e9;
    return ticks - double(uint64_t(ticks));
  }
  Clock::time_point epoch_{};
  uint64_t baseline_ = 0;
  double rate_ = 60.0;
  bool initialized_ = false;
};
// The console's "timescale" (src/console): the engine heartbeat runs 60 x this many
// simulation ticks per second. The simulation is frame-locked, so this is the game's speed.
// Read by the heartbeat hook (frame.cpp), which applies it to the pacing clock.
inline std::atomic<double>& NativeTimeScaleRequest() {
  static std::atomic<double> scale{1.0};
  return scale;
}

// Movie playback keeps the retail clocks. It stays paced only while movie draws
// keep arriving: a swap with no new draw since the previous swap counts as idle,
// and kIdleSwaps consecutive idle swaps release it. While paced, swaps run at
// the requested interval (60 Hz), so a 29.97 FPS movie leaves one idle swap
// between draws and a 15 FPS one three; eight tolerates a ~100 ms decode stall
// without releasing mid-movie, and costs ~133 ms of extra pacing after the end.
// Any new draw resets the count; the draw itself re-arms the caller's flag.
struct NativeMoviePacing {
  static constexpr uint32_t kIdleSwaps=8;
  uint64_t seen=0;
  uint32_t idle=0;
  // Returns the pacing state to keep for this swap.
  bool Swap(uint64_t draws,bool active) {
    if(draws!=seen) { seen=draws; idle=0; return active; }
    if(!active) { idle=0; return false; }
    return ++idle<kIdleSwaps;
  }
};

inline uint64_t NativePacingSteps(uint64_t current, uint64_t previous, uint32_t divisor) {
  // Retail sign-extends this field before unsigned division. Negative divisors
  // are not a supported native pacing configuration; never silently reinterpret.
  if (!divisor || divisor > INT32_MAX) throw std::invalid_argument("invalid native pacing divisor");
  return (current - previous) / divisor;
}
inline bool RetailPacingPending(uint64_t initial, uint64_t steps) {
  return initial < 2 && steps == initial;
}
// The native renderer already enforces presentation pacing. Consume an elapsed
// simulation tick immediately instead of the retail loop's extra-tick wait.
// Keep elapsed-step accounting: rendering at 60 Hz must not double game speed.
inline bool NativePacingPending(uint64_t steps) { return steps==0; }
inline uint32_t NativePacingResult(uint64_t steps) {
  return steps > 4 ? 1 : static_cast<uint32_t>(steps);
}
}  // namespace edf::native
