// SPDX-License-Identifier: GPL-3.0-or-later
// What the core reported through its log while one instruction ran.
#pragma once

#include <cstdint>

namespace cpufuzz
{
void ClearRaised();
std::uint32_t Raised();  // Exception bits
}
