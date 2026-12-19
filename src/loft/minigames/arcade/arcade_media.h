// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ui/canvas.h"
#include "util/json.h"
#include <functional>
#include <string>

namespace xc::loft::arcade {
using Fetch = std::function<json::Value(json::Value)>;
void refresh(const Fetch& fetch);
void poll(const Fetch& fetch);
const ui::Image* requestImage(const std::string& key, bool retry = false);
bool failed(const std::string& key);
}
