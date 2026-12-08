// SPDX-License-Identifier: GPL-2.0-or-later
// Small compile-time CRT compatibility layer, following Cosmo/gow3_xbox
// xbox/graphics/compat.h at fe8c66ed3a9bf151557c8f0af57009bdc955b042.
// No desktop Win32 API redirection or executable-memory changes here.
#pragma once
#include <cstdint>
#include <io.h>
#include "gow3_win_compat.h"
#ifndef _SSIZE_T_DEFINED
using ssize_t = intptr_t;
#define _SSIZE_T_DEFINED
#endif
#define fseeko _fseeki64
#define ftello _ftelli64
#define fileno _fileno
