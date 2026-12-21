#pragma once

#include "infra/plain/text.h"

#include <arpa/inet.h>
#include <charconv>
#include <string>
#include <string_view>
#include <system_error>

namespace Plain {
// Match the whole authority, not a prefix: 127.0.0.1:80@other goes to other.
// Never decide by DNS lookup; the answer could change before the request.
inline std::string_view hostWithoutPort(std::string_view authority) {
    const auto colon = authority.rfind(':');
    if (colon != std::string_view::npos && !endsWith(authority, "]")) {
        const auto port = authority.substr(colon + 1);
        int number = 0;
        const auto [end, error] = std::from_chars(port.begin(), port.end(), number);
        if (error != std::errc() || end != port.end() || number < 1 || number > 65535)
            return {};
        return authority.substr(0, colon);
    }
    return authority;
}

inline bool loopbackAuthority(std::string_view authority) {
    authority = hostWithoutPort(authority);
    if (lower(authority) == "localhost")
        return true;
    if (startsWith(authority, "[") && endsWith(authority, "]")) {
        const std::string host(authority.substr(1, authority.size() - 2));
        in6_addr address{};
        return inet_pton(AF_INET6, host.c_str(), &address) == 1 && IN6_IS_ADDR_LOOPBACK(&address);
    }
    in_addr address{};
    return startsWith(authority, "127.") && inet_pton(AF_INET, std::string(authority).c_str(), &address) == 1;
}

inline bool safeHubUrl(std::string_view url) {
    if (url.find('\0') != std::string_view::npos)
        return false;
    if (lower(url.substr(0, 8)) == "https://")
        return true;
    if (lower(url.substr(0, 7)) != "http://")
        return false;
    url.remove_prefix(7);
    return loopbackAuthority(url.substr(0, url.find('/')));
}

// Diagnostics may reach logs. Show only a simple HTTP origin, never userinfo,
// paths, queries, fragments or untrusted bytes from a malformed authority.
inline std::string hubUrlProblem(std::string_view url) {
    std::string message = "Hub URL";
    if (lower(url.substr(0, 7)) == "http://") {
        const auto origin = url.substr(0, url.find_first_of("/?#", 7));
        const auto host = hostWithoutPort(origin.substr(7));
        constexpr auto nameChars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-";
        if (!host.empty() && host.find_first_not_of(nameChars) == std::string_view::npos)
            message += " " + std::string(origin);
    }
    return message + ": use https:// unless the hub is on loopback";
}
}
