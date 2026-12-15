#pragma once

#include <algorithm>
#include <string>

// A name a file stem may give: [a-z0-9_]+, not starting with `_`.
inline bool nameFits(const std::string &stem)
{
  return !stem.empty() && stem[0] != '_' &&
         std::all_of(stem.begin(), stem.end(), [](char c)
                     { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
}
