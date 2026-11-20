// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file public_address.h
/// @brief Whether an IP address is on the public internet: the one address rule for every S.A.K.
///        fetch of an address someone else chose (the assistant's web_fetch, its download_file).
///
/// A fetch connects only to a public address, so a page, a redirect or a DNS answer cannot aim
/// S.A.K. at the technician's own machine, the customer's network, a carrier-grade NAT or a cloud
/// metadata service. IPv4 is public unless it falls in a special-purpose block (IANA's IPv4
/// special-purpose registry, plus the cloud metadata hosts). IPv6 is public only inside global
/// unicast (2000::/3) and outside its special blocks; an IPv6 form that carries an IPv4 address
/// (IPv4-mapped, IPv4-compatible, NAT64 under the well-known prefix or under a prefix the
/// network's DNS64 revealed, 6to4) is judged by that IPv4 address. An IPv6 address with a scope
/// (fe80::1%3) names a local interface and is never public. Pure: no lookup, no state.

#pragma once

#include <QHostAddress>
#include <QList>
#include <QString>

#include <cstdint>

namespace sak::net {

/// What an address is, for the public-address rule. Every kind but Public is refused.
enum class AddressKind : std::uint8_t {
    Public,
    /// Not an IPv4 or IPv6 address at all (a null QHostAddress).
    NotAnAddress,
    /// An IPv6 address with a scope (zone) id: a local interface.
    ScopedIpv6,
    /// 0.0.0.0/8 ("this network") and the IPv6 unspecified address ::.
    Unspecified,
    Loopback,
    /// 10/8, 172.16/12, 192.168/16.
    Private,
    /// 100.64/10 (and Alibaba's metadata host 100.100.100.200 inside it).
    CarrierGradeNat,
    /// 169.254/16 (with the AWS, Google, Azure and OpenStack metadata host) and fe80::/10.
    LinkLocal,
    /// 192.0.0.0/24 (with Oracle's metadata host) and 2001::/23 (with Teredo).
    IetfProtocol,
    /// 192.0.2/24, 198.51.100/24, 203.0.113/24, 2001:db8::/32 and 3fff::/20.
    Documentation,
    /// 192.88.99.0/24, the retired 6to4 relay anycast block.
    Relay6to4Anycast,
    /// 198.18/15.
    Benchmarking,
    /// 224/4 and ff00::/8.
    Multicast,
    /// 240/4, the reserved block below the broadcast address.
    Reserved,
    /// 255.255.255.255.
    Broadcast,
    /// Azure's WireServer, 168.63.129.16: a public-range address that answers only inside Azure.
    CloudMetadata,
    /// fc00::/7 (with AWS's metadata host fd00:ec2::254).
    UniqueLocal,
    /// fec0::/10, the deprecated IPv6 site-local block.
    SiteLocal,
    /// Any other IPv6 address outside global unicast 2000::/3 (64:ff9b:1::/48 local-use NAT64
    /// among them).
    NotGlobalUnicast,
};

/// A NAT64 prefix a DNS64 network synthesizes IPv6 answers under (RFC 6052): its first @p length
/// bits, with every bit past the length zero. An answer under it reaches the IPv4 address it
/// carries, so it is judged by that address.
struct Nat64Prefix {
    std::uint64_t high{0};
    std::uint64_t low{0};
    int length{0};

    bool operator==(const Nat64Prefix&) const = default;
};

/// What @p address is. An address under one of @p nat64 is judged by the IPv4 address it carries.
[[nodiscard]] AddressKind classifyAddress(const QHostAddress& address,
                                          const QList<Nat64Prefix>& nat64 = {});

/// classifyAddress(@p address, @p nat64) == AddressKind::Public.
[[nodiscard]] bool isPublicAddress(const QHostAddress& address,
                                   const QList<Nat64Prefix>& nat64 = {});

/// The kind in words, for a refusal or a log line ("private", "carrier-grade NAT").
[[nodiscard]] QString addressKindName(AddressKind kind);

/// The NAT64 prefixes the answers for ipv4only.arpa reveal (RFC 7050): each synthesized IPv6
/// answer carries one of that name's two IPv4 addresses (192.0.0.170, 192.0.0.171), and the
/// prefix length is the RFC 6052 layout (96, 64, 56, 48, 40 or 32 bits) that finds it. IPv4
/// answers carry no prefix. Each prefix is listed once.
[[nodiscard]] QList<Nat64Prefix> nat64PrefixesOf(const QList<QHostAddress>& answers);

/// True when @p answers is what a resolver with no DNS64 gives for ipv4only.arpa: at least one
/// answer, every one of them one of that name's two IPv4 addresses. ipv4only.arpa has no AAAA
/// record by definition (RFC 7050), so a DNS64 in the resolver's path adds a synthesized IPv6
/// answer; anything else (no answer, another address) proves nothing.
[[nodiscard]] bool showsNoNat64(const QList<QHostAddress>& answers);

}  // namespace sak::net
