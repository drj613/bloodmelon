// SPDX-License-Identifier: GPL-3.0-or-later
// Instructions and cycles of the reference engine over the commands of vector files.
#pragma once

#include <string>
#include <vector>

namespace g3dvec
{
int Bench(const std::vector<std::string>& files, int repeat);
}
