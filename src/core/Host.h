/* SPDX-License-Identifier: MIT */
#pragma once

#include <cstdint>
#include <functional>
#include <string_view>

namespace harness::core {

void hostLog(int32_t level, std::string_view message);
bool hostIsMainThread();
bool hostPostMainThread(std::function<void()> task);

} // namespace harness::core
