// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file hfs_btree_node_offset.h
/// @brief Where an HFS+ B-tree node starts in its special file's fork (catalog, extents overflow
/// or attributes) when the node number comes from the disk: bounded by the tree's node count and
/// multiplied in 64 bits, so a link 4 GiB or more into a fork never wraps onto another node.

#include <cstdint>
#include <limits>
#include <optional>

namespace sak {

// Two 32-bit factors always fit in 64 bits, so hfsTreeNodeOffset cannot overflow.
static_assert(std::numeric_limits<uint32_t>::max() <=
              std::numeric_limits<uint64_t>::max() / std::numeric_limits<uint32_t>::max());

/// The byte offset of node @p node in a B-tree fork of @p node_size byte nodes: the node number
/// times the node size, widened to 64 bits before the multiply. nullopt when @p node is not below
/// @p total_nodes, a link outside the tree. Two 32-bit factors cannot overflow 64 bits, so that is
/// the only refusal.
[[nodiscard]] inline std::optional<uint64_t> hfsTreeNodeOffset(uint32_t node,
                                                               uint32_t node_size,
                                                               uint32_t total_nodes) {
    if (node >= total_nodes) {
        return std::nullopt;
    }
    return static_cast<uint64_t>(node) * node_size;
}

}  // namespace sak
