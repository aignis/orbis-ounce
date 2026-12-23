#pragma once
#include <cassert>
#include <cstdlib>
#define ASSERT(x) assert(x)
#define ASSERT_MSG(x,...) assert(x)
#define LOG_ERROR(...) ((void)0)
#define UNREACHABLE_MSG(...) std::abort()
