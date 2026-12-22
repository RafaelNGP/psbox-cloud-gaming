// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// On-demand downloader and in-memory cache for dynamic Loft shop/avatar sprites.
#pragma once

#include "ui/canvas.h"
#include "util/json.h"

#include <functional>
#include <string>

namespace xc::loft::dynamic_media {

using Fetch = std::function<json::Value(json::Value)>;

void refresh(const Fetch& fetch);
bool poll(const Fetch& fetch);
const ui::Image* requestSprite(const std::string& spriteName);
void resetForTests();

} // namespace xc::loft::dynamic_media
