// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file public_address.cpp
/// @brief The public-address rule: IANA's special-purpose registries as tables, first match wins.

#include "sak/public_address.h"

#include <QLatin1StringView>

#include <algorithm>
#include <array>
#include <cstddef>

namespace sak::net {

namespace {

constexpr int kIpv4Bits = 32;
constexpr int kHalfBits = 64;
constexpr unsigned kBitsPerOctet = 8U;
constexpr std::size_t kIpv6Octets = 16;
constexpr std::size_t kIpv4Octets = 4;
constexpr std::size_t kHalfOctets = 8;
/// RFC 6052's "u" octet (bits 64 to 71), which never carries IPv4 bits.
constexpr std::size_t kNat64UOctet = 8;
constexpr std::uint64_t kOctetMask = 0xFFU;
constexpr std::uint64_t kIpv4Mask = 0xFF'FF'FF'FFU;
/// 6to4's IPv4 address sits below its 16-bit prefix: bits 16 to 47 of the high half.
constexpr unsigned kSixToFourShift = 16U;

/// a.b.c.d as one number, for the tables below.
constexpr std::uint32_t ipv4(std::uint32_t first,
                             std::uint32_t second,
                             std::uint32_t third,
                             std::uint32_t fourth) {
    return (((((first << kBitsPerOctet) | second) << kBitsPerOctet) | third) << kBitsPerOctet) |
           fourth;
}

struct Ipv4Range {
    std::uint32_t network;
    int bits;
    AddressKind kind;
};

/// One row of an IPv4 table: [first address, prefix length], and what the block is.
constexpr Ipv4Range v4Range(std::uint32_t network, int bits, AddressKind kind) {
    return Ipv4Range{.network = network, .bits = bits, .kind = kind};
}

/// IANA's IPv4 special-purpose registry (read 2026-09-27) and the cloud metadata hosts, as
/// [first address, prefix length]. 169.254.169.254 (AWS, Google, Azure, OpenStack) is in the
/// link-local block, Alibaba's 100.100.100.200 in carrier-grade NAT, Oracle's 192.0.0.192 in the
/// IETF block; Azure's WireServer is a public-range address listed by itself. The two /32 rows
/// come first so they are named for what they are.
constexpr auto kIpv4Ranges = std::to_array<Ipv4Range>({
    v4Range(ipv4(168, 63, 129, 16), 32, AddressKind::CloudMetadata),
    v4Range(ipv4(255, 255, 255, 255), 32, AddressKind::Broadcast),
    v4Range(ipv4(0, 0, 0, 0), 8, AddressKind::Unspecified),
    v4Range(ipv4(10, 0, 0, 0), 8, AddressKind::Private),
    v4Range(ipv4(100, 64, 0, 0), 10, AddressKind::CarrierGradeNat),
    v4Range(ipv4(127, 0, 0, 0), 8, AddressKind::Loopback),
    v4Range(ipv4(169, 254, 0, 0), 16, AddressKind::LinkLocal),
    v4Range(ipv4(172, 16, 0, 0), 12, AddressKind::Private),
    v4Range(ipv4(192, 0, 0, 0), 24, AddressKind::IetfProtocol),
    v4Range(ipv4(192, 0, 2, 0), 24, AddressKind::Documentation),
    v4Range(ipv4(192, 88, 99, 0), 24, AddressKind::Relay6to4Anycast),
    v4Range(ipv4(192, 168, 0, 0), 16, AddressKind::Private),
    v4Range(ipv4(198, 18, 0, 0), 15, AddressKind::Benchmarking),
    v4Range(ipv4(198, 51, 100, 0), 24, AddressKind::Documentation),
    v4Range(ipv4(203, 0, 113, 0), 24, AddressKind::Documentation),
    v4Range(ipv4(224, 0, 0, 0), 4, AddressKind::Multicast),
    v4Range(ipv4(240, 0, 0, 0), 4, AddressKind::Reserved),
});

/// An IPv6 address as two 64-bit halves, most significant first.
struct Ipv6Value {
    std::uint64_t high{0};
    std::uint64_t low{0};
};

struct Ipv6Range {
    Ipv6Value prefix;
    int bits{0};
    AddressKind kind{};
};

/// One row of an IPv6 table: the prefix as its two halves, its length, and what the block is.
constexpr Ipv6Range v6Range(std::uint64_t high, std::uint64_t low, int bits, AddressKind kind) {
    return Ipv6Range{.prefix = Ipv6Value{.high = high, .low = low}, .bits = bits, .kind = kind};
}

/// The two IPv6 addresses named on their own, before any prefix: :: and ::1.
constexpr auto kIpv6Exact = std::to_array<Ipv6Range>({
    v6Range(0U, 0U, 128, AddressKind::Unspecified),
    v6Range(0U, 1U, 128, AddressKind::Loopback),
});

/// IPv6 forms that carry an IPv4 address in their last 32 bits, judged by that address:
/// IPv4-mapped ::ffff:0:0/96, IPv4-compatible ::/96, and the well-known NAT64 prefix DNS64
/// answers with, 64:ff9b::/96.
constexpr auto kIpv6EmbeddedIpv4 = std::to_array<Ipv6Range>({
    v6Range(0U, 0xFF'FF'00'00'00'00U, 96, AddressKind::Public),
    v6Range(0U, 0U, 96, AddressKind::Public),
    v6Range(0x64'FF'9B'00'00'00'00U, 0U, 96, AddressKind::Public),
});

/// 6to4, 2002::/16, carries its IPv4 address in bits 16 to 47.
constexpr auto kIpv6SixToFour = v6Range(0x20'02'00'00'00'00'00'00U, 0U, 16, AddressKind::Public);

/// Blocks outside global unicast named for what they are: fc00::/7, fe80::/10, fec0::/10 and
/// ff00::/8.
constexpr auto kIpv6Local = std::to_array<Ipv6Range>({
    v6Range(0xFC'00'00'00'00'00'00'00U, 0U, 7, AddressKind::UniqueLocal),
    v6Range(0xFE'80'00'00'00'00'00'00U, 0U, 10, AddressKind::LinkLocal),
    v6Range(0xFE'C0'00'00'00'00'00'00U, 0U, 10, AddressKind::SiteLocal),
    v6Range(0xFF'00'00'00'00'00'00'00U, 0U, 8, AddressKind::Multicast),
});

/// IPv6 is public only inside global unicast, 2000::/3.
constexpr auto kIpv6GlobalUnicast = v6Range(0x20'00'00'00'00'00'00'00U, 0U, 3, AddressKind::Public);

/// Special blocks inside global unicast: the IETF protocol block 2001::/23 (Teredo among it) and
/// the two documentation prefixes, 2001:db8::/32 and 3fff::/20.
constexpr auto kIpv6SpecialGlobal = std::to_array<Ipv6Range>({
    v6Range(0x20'01'00'00'00'00'00'00U, 0U, 23, AddressKind::IetfProtocol),
    v6Range(0x20'01'0D'B8'00'00'00'00U, 0U, 32, AddressKind::Documentation),
    v6Range(0x3F'FF'00'00'00'00'00'00U, 0U, 20, AddressKind::Documentation),
});

/// The NAT64 prefix lengths RFC 6052 defines, longest first.
constexpr auto kNat64PrefixLengths = std::to_array<int>({96, 64, 56, 48, 40, 32});

/// ipv4only.arpa's two IPv4 addresses (RFC 7050).
constexpr auto kNat64DiscoveryAddresses = std::to_array<std::uint32_t>({
    ipv4(192, 0, 0, 170),
    ipv4(192, 0, 0, 171),
});

struct AddressKindName {
    AddressKind kind{};
    QLatin1StringView name;
};

constexpr AddressKindName kindName(AddressKind kind, QLatin1StringView name) {
    return AddressKindName{.kind = kind, .name = name};
}

/// Each kind in words, in the enum's order (checked below).
constexpr auto kAddressKindNames = std::to_array<AddressKindName>({
    kindName(AddressKind::Public, QLatin1StringView("public")),
    kindName(AddressKind::NotAnAddress, QLatin1StringView("not an address")),
    kindName(AddressKind::ScopedIpv6, QLatin1StringView("a scoped local IPv6 address")),
    kindName(AddressKind::Unspecified, QLatin1StringView("unspecified")),
    kindName(AddressKind::Loopback, QLatin1StringView("loopback")),
    kindName(AddressKind::Private, QLatin1StringView("private")),
    kindName(AddressKind::CarrierGradeNat, QLatin1StringView("carrier-grade NAT")),
    kindName(AddressKind::LinkLocal, QLatin1StringView("link-local")),
    kindName(AddressKind::IetfProtocol, QLatin1StringView("IETF protocol assignment")),
    kindName(AddressKind::Documentation, QLatin1StringView("documentation")),
    kindName(AddressKind::Relay6to4Anycast, QLatin1StringView("6to4 relay anycast")),
    kindName(AddressKind::Benchmarking, QLatin1StringView("benchmarking")),
    kindName(AddressKind::Multicast, QLatin1StringView("multicast")),
    kindName(AddressKind::Reserved, QLatin1StringView("reserved")),
    kindName(AddressKind::Broadcast, QLatin1StringView("broadcast")),
    kindName(AddressKind::CloudMetadata, QLatin1StringView("cloud metadata")),
    kindName(AddressKind::UniqueLocal, QLatin1StringView("unique-local")),
    kindName(AddressKind::SiteLocal, QLatin1StringView("site-local")),
    kindName(AddressKind::NotGlobalUnicast, QLatin1StringView("outside IPv6 global unicast")),
});

constexpr bool addressKindNamesInOrder() {
    for (std::size_t index = 0; index < kAddressKindNames.size(); ++index) {
        if (static_cast<std::size_t>(kAddressKindNames.at(index).kind) != index) {
            return false;
        }
    }
    return true;
}
static_assert(kAddressKindNames.size() ==
                  static_cast<std::size_t>(AddressKind::NotGlobalUnicast) + 1,
              "every address kind has its words");
static_assert(addressKindNamesInOrder(), "the address kind names are in the enum's order");

bool inIpv4Range(std::uint32_t value, const Ipv4Range& range) {
    const std::uint32_t mask =
        range.bits == 0 ? 0U : ~std::uint32_t{0} << static_cast<unsigned>(kIpv4Bits - range.bits);
    return (value & mask) == (range.network & mask);
}

/// The first @p bits of each half compared, without a 64-bit shift (undefined in C++).
bool samePrefix(std::uint64_t value, std::uint64_t prefix, int bits) {
    if (bits <= 0) {
        return true;
    }
    if (bits >= kHalfBits) {
        return value == prefix;
    }
    const auto shift = static_cast<unsigned>(kHalfBits - bits);
    return (value >> shift) == (prefix >> shift);
}

bool inIpv6Range(const Ipv6Value& value, const Ipv6Value& prefix, int bits) {
    if (bits <= kHalfBits) {
        return samePrefix(value.high, prefix.high, bits);
    }
    return value.high == prefix.high && samePrefix(value.low, prefix.low, bits - kHalfBits);
}

bool inIpv6Range(const Ipv6Value& value, const Ipv6Range& range) {
    return inIpv6Range(value, range.prefix, range.bits);
}

AddressKind classifyIpv4(std::uint32_t value) {
    const auto found = std::ranges::find_if(kIpv4Ranges, [value](const Ipv4Range& range) {
        return inIpv4Range(value, range);
    });
    return found == kIpv4Ranges.end() ? AddressKind::Public : found->kind;
}

Ipv6Value ipv6ValueOf(const QHostAddress& address) {
    const Q_IPV6ADDR bytes = address.toIPv6Address();
    std::array<quint8, kIpv6Octets> octets{};
    std::ranges::copy(bytes.c, octets.begin());
    Ipv6Value value;
    for (std::size_t index = 0; index < kHalfOctets; ++index) {
        value.high = (value.high << kBitsPerOctet) | octets.at(index);
        value.low = (value.low << kBitsPerOctet) | octets.at(index + kHalfOctets);
    }
    return value;
}

/// Octet @p index (0 = first) of an IPv6 address.
std::uint64_t octetOf(const Ipv6Value& value, std::size_t index) {
    if (index < kHalfOctets) {
        return (value.high >> (kBitsPerOctet * (kHalfOctets - 1 - index))) & kOctetMask;
    }
    return (value.low >> (kBitsPerOctet * (kIpv6Octets - 1 - index))) & kOctetMask;
}

/// The IPv4 address an address under a NAT64 prefix of @p length bits carries (RFC 6052 2.2):
/// the four octets after the prefix, skipping the u octet, or the last 32 bits under a /96.
std::uint32_t embeddedIpv4(const Ipv6Value& value, int length) {
    const std::size_t first = static_cast<std::size_t>(length) / kBitsPerOctet;
    std::uint64_t result = 0;
    for (std::size_t offset = 0; offset < kIpv4Octets; ++offset) {
        std::size_t index = first + offset;
        if (first >= kIpv6Octets - kIpv4Octets) {
            index = kIpv6Octets - kIpv4Octets + offset;
        } else if (index >= kNat64UOctet) {
            ++index;
        }
        result = (result << kBitsPerOctet) | octetOf(value, index);
    }
    return static_cast<std::uint32_t>(result & kIpv4Mask);
}

/// @p value with every bit past the first @p length cleared.
Nat64Prefix prefixOf(const Ipv6Value& value, int length) {
    const auto keep = [](std::uint64_t half, int bits) -> std::uint64_t {
        if (bits <= 0) {
            return 0U;
        }
        return bits >= kHalfBits
                   ? half
                   : half & (~std::uint64_t{0} << static_cast<unsigned>(kHalfBits - bits));
    };
    return Nat64Prefix{
        .high = keep(value.high, length),
        .low = keep(value.low, length - kHalfBits),
        .length = length,
    };
}

/// The answers' order of checks after the discovered NAT64 prefixes: named addresses, then the
/// IPv4-carrying forms, then the local blocks, then global unicast and its special blocks.
AddressKind classifyIpv6(const Ipv6Value& value) {
    for (const Ipv6Range& range : kIpv6Exact) {
        if (inIpv6Range(value, range)) {
            return range.kind;
        }
    }
    for (const Ipv6Range& range : kIpv6EmbeddedIpv4) {
        if (inIpv6Range(value, range)) {
            return classifyIpv4(static_cast<std::uint32_t>(value.low & kIpv4Mask));
        }
    }
    if (inIpv6Range(value, kIpv6SixToFour)) {
        return classifyIpv4(
            static_cast<std::uint32_t>((value.high >> kSixToFourShift) & kIpv4Mask));
    }
    for (const Ipv6Range& range : kIpv6Local) {
        if (inIpv6Range(value, range)) {
            return range.kind;
        }
    }
    if (!inIpv6Range(value, kIpv6GlobalUnicast)) {
        return AddressKind::NotGlobalUnicast;
    }
    const auto special = std::ranges::find_if(kIpv6SpecialGlobal, [&value](const Ipv6Range& range) {
        return inIpv6Range(value, range);
    });
    return special == kIpv6SpecialGlobal.end() ? AddressKind::Public : special->kind;
}

bool isDiscoveryAddress(std::uint32_t value) {
    return std::ranges::find(kNat64DiscoveryAddresses, value) != kNat64DiscoveryAddresses.end();
}

}  // namespace

AddressKind classifyAddress(const QHostAddress& address, const QList<Nat64Prefix>& nat64) {
    switch (address.protocol()) {
    case QAbstractSocket::IPv4Protocol:
        return classifyIpv4(address.toIPv4Address());
    case QAbstractSocket::IPv6Protocol:
        break;
    case QAbstractSocket::AnyIPProtocol:
        return AddressKind::Unspecified;
    case QAbstractSocket::UnknownNetworkLayerProtocol:
        return AddressKind::NotAnAddress;
    }
    if (!address.scopeId().isEmpty()) {
        return AddressKind::ScopedIpv6;
    }
    const Ipv6Value value = ipv6ValueOf(address);
    // An answer under a prefix this network's DNS64 synthesizes reaches the IPv4 address it
    // carries, whatever global-unicast block the prefix itself sits in.
    for (const Nat64Prefix& prefix : nat64) {
        if (inIpv6Range(value, Ipv6Value{.high = prefix.high, .low = prefix.low}, prefix.length)) {
            return classifyIpv4(embeddedIpv4(value, prefix.length));
        }
    }
    return classifyIpv6(value);
}

bool isPublicAddress(const QHostAddress& address, const QList<Nat64Prefix>& nat64) {
    return classifyAddress(address, nat64) == AddressKind::Public;
}

QString addressKindName(AddressKind kind) {
    return {kAddressKindNames.at(static_cast<std::size_t>(kind)).name};
}

QList<Nat64Prefix> nat64PrefixesOf(const QList<QHostAddress>& answers) {
    QList<Nat64Prefix> found;
    for (const QHostAddress& answer : answers) {
        if (answer.protocol() != QAbstractSocket::IPv6Protocol || !answer.scopeId().isEmpty()) {
            continue;
        }
        const Ipv6Value value = ipv6ValueOf(answer);
        for (const int length : kNat64PrefixLengths) {
            const Nat64Prefix prefix = prefixOf(value, length);
            if (isDiscoveryAddress(embeddedIpv4(value, length)) && !found.contains(prefix)) {
                found.append(prefix);
            }
        }
    }
    return found;
}

bool showsNoNat64(const QList<QHostAddress>& answers) {
    return !answers.isEmpty() && std::ranges::all_of(answers, [](const QHostAddress& answer) {
        return answer.protocol() == QAbstractSocket::IPv4Protocol &&
               isDiscoveryAddress(answer.toIPv4Address());
    });
}

}  // namespace sak::net
