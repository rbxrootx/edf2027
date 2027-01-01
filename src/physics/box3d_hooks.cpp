#include "blasts.h"
#include "../console/console_guest.h"
#include <rex/hook.h>
#include <rex/types.h>

// The original effect reads the four floats at r4 immediately on entry.
// r4 can refer to a scratch vector on the calling thread's guest stack.
// Copy its position while valid and leave all gameplay and effects intact.
REX_EXTERN(__imp__sub_8210FF78);
REX_HOOK_RAW(sub_8210FF78) {
  const auto p=ctx.r4.u32;
  if(p && p<=UINT32_MAX-15u) {
    const edf::console::GuestMemory m(base);
    edf::physics::ExplosionEvents().Publish(
      {m.F32(p),m.F32(p+4),m.F32(p+8),float(ctx.f1.f64),m.U32(0x8257C304u)});
  }
  __imp__sub_8210FF78(ctx,base);
}
