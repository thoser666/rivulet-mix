/*
 * Master Audio Mix plugin for OBS Studio
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <https://www.gnu.org/licenses/>
 */

/*
 * Force-included on MinGW builds only (see CMakeLists.txt). Some libobs
 * headers (util/threading-windows.h) reference MSVC intrinsics that are
 * declared in MSVC's <intrin.h> but missing from MinGW. MinGW's own
 * <intrin.h> provides the _Interlocked* family; we only need to supply
 * the few __iso_volatile_* helpers and _InterlockedExchange8, which are
 * trivial wrappers on x86/x64.
 *
 * MSVC builds are unaffected (this file is not force-included there).
 */

#if defined(__GNUC__) && !defined(_MSC_VER)

#include <intrin.h>

static __inline__ long __cdecl __iso_volatile_load32(const volatile void *p)
{
	return *(const volatile long *)p;
}

static __inline__ char __cdecl __iso_volatile_load8(const volatile void *p)
{
	return *(const volatile char *)p;
}

static __inline__ char __cdecl _InterlockedExchange8(volatile char *p,
						     char v)
{
	char previous = *p;
	*p = v;
	return previous;
}

#endif /* __GNUC__ && !_MSC_VER */
