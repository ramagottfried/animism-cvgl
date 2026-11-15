#pragma once

namespace cvgl
{
// Which build this binary is, e.g. "9951f7f+dirty, built 2026-11-15 14:02:10".
// "+dirty" means tracked files differed from the commit when it was built. The time is
// when the build last ran, so the binary matches the source tree as of that moment.
// Defined in a file CMake regenerates on every build (scripts/write_build_stamp.cmake).
const char *buildStamp();
} // namespace cvgl
