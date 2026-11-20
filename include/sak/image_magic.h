// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file image_magic.h
/// @brief A picture's type from the magic bytes it starts with, never from a name or a type
/// someone else claims: the HTML email writer's inline images and the AI chat's pasted pictures.
/// It reads only the first bytes and decodes nothing (no image library). Not the email preview's
/// sniffImageMime, which asks Qt what it can render: that answers a different question.

#include <QByteArray>
#include <QLatin1StringView>
#include <QString>

namespace sak {

inline constexpr QLatin1StringView kImageMimePng{"image/png"};
inline constexpr QLatin1StringView kImageMimeJpeg{"image/jpeg"};
inline constexpr QLatin1StringView kImageMimeGif{"image/gif"};
inline constexpr QLatin1StringView kImageMimeWebp{"image/webp"};
inline constexpr QLatin1StringView kImageMimeBmp{"image/bmp"};

/// The type @p bytes start with: PNG, JPEG, GIF, WebP or BMP (one of the constants above); empty
/// for anything else.
[[nodiscard]] QString imageMimeFromMagic(const QByteArray& bytes);

}  // namespace sak
