#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace edf::net {

struct Endpoint {
  std::string host;
  uint16_t port = 27717;
  std::string Text() const { return host + ":" + std::to_string(port); }
};

inline bool ParseEndpoint(std::string_view text, Endpoint& out, uint16_t default_port = 27717) {
  if (text.empty() || text.size() > 255) return false;
  uint16_t port = default_port;
  if (const auto colon = text.rfind(':'); colon != std::string_view::npos) {
    const auto part = text.substr(colon + 1);
    const auto [end, ec] = std::from_chars(part.data(), part.data() + part.size(), port);
    if (ec != std::errc{} || end != part.data() + part.size() || !port) return false;
    text = text.substr(0, colon);
  }
  if (text.empty() || text.size() > 253 || text.back() == '.') return false;
  const bool numeric = text.find_first_not_of("0123456789.") == std::string_view::npos;
  unsigned segments = 0;
  auto rest = text;
  while (!rest.empty()) {
    const auto dot = rest.find('.');
    const auto label = rest.substr(0, dot);
    if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-' ||
        label.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-")
            != std::string_view::npos) return false;
    if (numeric) {
      unsigned value = 0;
      if ((label.size() > 1 && label.front() == '0') ||
          std::from_chars(label.data(), label.data() + label.size(), value).ec != std::errc{} ||
          value > 255 || (!segments && (!value || value >= 224))) return false;
    }
    ++segments;
    if (dot == std::string_view::npos) break;
    rest.remove_prefix(dot + 1);
  }
  if (numeric && segments != 4) return false;
  out = {std::string(text), port};
  for (auto& c : out.host) if (c >= 'A' && c <= 'Z') c = char(c + 'a' - 'A');
  return true;
}

struct Invite {
  Endpoint address;
  std::string code;
  std::string relay_ticket;

  std::string Text() const {
    const auto suffix = relay_ticket.empty() ? "" : "/" + relay_ticket;
    return (relay_ticket.empty() ? "edf://" : "edf+relay://") + address.Text() + suffix + "/" + code;
  }
};

inline bool IsHex(std::string_view text, size_t count) {
  return text.size() == count && text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

// Clipboard input is data only. Do not launch a protocol handler or interpret a command.
inline std::optional<Invite> ParseInvite(std::string_view value, bool host = false) {
  if (value.size() > 400) return {};
  while (!value.empty() && (value.back() == '\r' || value.back() == '\n' ||
                            value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
  Invite invite;
  const bool relay = value.starts_with(host ? "edf-relay://" : "edf+relay://");
  if (relay) value.remove_prefix(12);
  else if (!host) {
    if (!value.starts_with("edf://")) return {};
    value.remove_prefix(6);
  }
  const auto slash = value.find('/');
  if (!ParseEndpoint(value.substr(0, slash), invite.address, relay ? 27719 : 27717)) return {};
  if (slash == std::string_view::npos) return host && !relay ? std::optional{invite} : std::nullopt;
  value.remove_prefix(slash + 1);
  if (relay) {
    const auto split = value.find('/');
    if (!IsHex(value.substr(0, split), 64)) return {};
    invite.relay_ticket = value.substr(0, split);
    if (host) return split == std::string_view::npos ? std::optional{invite} : std::nullopt;
    if (split == std::string_view::npos) return {};
    value.remove_prefix(split + 1);
  }
  if (host || !IsHex(value, 24)) return {};
  invite.code = value;
  return invite;
}

}  // namespace edf::net
