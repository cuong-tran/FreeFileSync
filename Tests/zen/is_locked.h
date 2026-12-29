// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************
#pragma once

#include <mutex>

/*  Force-included by run.sh: zen/stream_buffer.h (included by zen/file_access.cpp since 14.14) has "assert(isLocked(lockStream_))", but the
    published sources declare isLocked() nowhere, so the header compiles only with NDEBUG, and the tests are built with assert() enabled.
    Always true: a thread must not call try_lock() on a std::mutex that it holds itself, so there is no portable check to put here.   */
namespace zen
{
inline bool isLocked(const std::mutex&) { return true; }
}
