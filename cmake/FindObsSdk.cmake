# FindObsSdk.cmake
#
# Locates the OBS Studio SDK for plugin development and defines the
# imported targets OBS::libobs and OBS::obs-frontend-api.
#
# NOTE: This module is intentionally NOT named FindLibObs.cmake. CMake looks
# up finder modules by package name ("Findlibobs.cmake" for package libobs);
# on case-insensitive file systems (Windows) it would pick up this module
# when libobsConfig.cmake calls find_dependency(libobs), causing infinite
# recursion. The module name is therefore distinct from every package name
# it searches for.
#
# Resolution order:
#   1. Official SDK installs: find_package(libobs CONFIG) and
#      find_package(obs-frontend-api CONFIG) (as used by the
#      obs-plugintemplate). Point CMAKE_PREFIX_PATH at the SDK.
#   2. Development fallback (no SDK installed):
#        OBS_SOURCE_DIR  - path to an obs-studio source checkout
#                          (defaults to ${CMAKE_CURRENT_SOURCE_DIR}/deps/obs-studio)
#        OBS_BIN_DIR     - directory containing obs.dll and
#                          obs-frontend-api.dll (e.g. from the portable
#                          OBS Studio ZIP)

include(FindPackageHandleStandardArgs)

# --- 1) Official SDK -------------------------------------------------------
find_package(libobs CONFIG QUIET)
find_package(obs-frontend-api CONFIG QUIET)

if(TARGET OBS::libobs AND TARGET OBS::obs-frontend-api)
	set(ObsSdk_FOUND TRUE)
	set(ObsSdk_SDK_MODE TRUE)
	message(STATUS "FindObsSdk: using OBS SDK (config mode)")
	return()
endif()

# --- 2) Development fallback ------------------------------------------------
set(OBS_SOURCE_DIR "${OBS_SOURCE_DIR}" CACHE PATH
	"Path to an obs-studio source checkout")
set(OBS_BIN_DIR "${OBS_BIN_DIR}" CACHE PATH
	"Directory containing obs.dll / obs-frontend-api.dll")

if(NOT OBS_SOURCE_DIR)
	set(OBS_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/deps/obs-studio")
endif()

if(NOT OBS_BIN_DIR)
	set(OBS_BIN_DIR "$ENV{OBS_BIN_DIR}")
endif()

set(_libobs_inc "${OBS_SOURCE_DIR}/libobs")
set(_frontend_inc "${OBS_SOURCE_DIR}/frontend/api")

find_path(LibObs_INCLUDE_DIR obs.h PATHS "${_libobs_inc}" NO_DEFAULT_PATH)
find_path(LibObs_FRONTEND_INCLUDE_DIR obs-frontend-api.h
	PATHS "${_frontend_inc}" NO_DEFAULT_PATH)

set(_libobs_dll "${OBS_BIN_DIR}/obs.dll")
set(_frontend_dll "${OBS_BIN_DIR}/obs-frontend-api.dll")

# libobs/util/threading.h unconditionally includes <pthread.h>. The
# official SDK bundles w32-pthreads; in devel mode it lives in the source
# checkout under deps/w32-pthreads.
set(_libobs_include_dirs "${LibObs_INCLUDE_DIR}")
if(WIN32 AND EXISTS "${OBS_SOURCE_DIR}/deps/w32-pthreads/pthread.h")
	list(APPEND _libobs_include_dirs "${OBS_SOURCE_DIR}/deps/w32-pthreads")
endif()

set(LibObs_DEVEL_MODE FALSE)
if(LibObs_INCLUDE_DIR AND LibObs_FRONTEND_INCLUDE_DIR
   AND EXISTS "${_libobs_dll}" AND EXISTS "${_frontend_dll}")
	set(LibObs_DEVEL_MODE TRUE)
endif()

if(LibObs_DEVEL_MODE)
	# Import libraries:
	#   - MSVC: obs.lib / obs-frontend-api.lib (generated from the DLLs with
	#     `lib /def:<name>.def /machine:x64`, see deps/obs-implib/)
	#   - MinGW: libobs.dll.a / libobs-frontend-api.dll.a (gendef/dlltool)
	#   - fallback: the DLL itself.
	if(MSVC AND EXISTS "${OBS_BIN_DIR}/obs.lib")
		set(_libobs_implib "${OBS_BIN_DIR}/obs.lib")
	elseif(EXISTS "${OBS_BIN_DIR}/libobs.dll.a")
		set(_libobs_implib "${OBS_BIN_DIR}/libobs.dll.a")
	else()
		set(_libobs_implib "${_libobs_dll}")
	endif()
	if(MSVC AND EXISTS "${OBS_BIN_DIR}/obs-frontend-api.lib")
		set(_frontend_implib "${OBS_BIN_DIR}/obs-frontend-api.lib")
	elseif(EXISTS "${OBS_BIN_DIR}/libobs-frontend-api.dll.a")
		set(_frontend_implib "${OBS_BIN_DIR}/libobs-frontend-api.dll.a")
	else()
		set(_frontend_implib "${_frontend_dll}")
	endif()

	if(NOT TARGET OBS::libobs)
		add_library(OBS::libobs SHARED IMPORTED)
		set_target_properties(OBS::libobs PROPERTIES
			IMPORTED_LOCATION "${_libobs_dll}"
			IMPORTED_IMPLIB "${_libobs_implib}"
			INTERFACE_INCLUDE_DIRECTORIES "${_libobs_include_dirs}")
	endif()
	if(NOT TARGET OBS::obs-frontend-api)
		add_library(OBS::obs-frontend-api SHARED IMPORTED)
		set_target_properties(OBS::obs-frontend-api PROPERTIES
			IMPORTED_LOCATION "${_frontend_dll}"
			IMPORTED_IMPLIB "${_frontend_implib}"
			INTERFACE_INCLUDE_DIRECTORIES
				"${LibObs_FRONTEND_INCLUDE_DIR};${LibObs_INCLUDE_DIR}")
	endif()

	# OBS bundles a Win32 pthreads implementation (w32-pthreads.dll). libobs
	# headers and plugins use pthread_mutex_t directly, so MSVC Windows
	# plugins must link against it (MinGW uses its own libwinpthread).
	if(MSVC AND WIN32 AND EXISTS "${OBS_BIN_DIR}/w32-pthreads.dll")
		set(_pthread_dll "${OBS_BIN_DIR}/w32-pthreads.dll")
		if(EXISTS "${OBS_BIN_DIR}/w32-pthreads.lib")
			set(_pthread_implib "${OBS_BIN_DIR}/w32-pthreads.lib")
		else()
			set(_pthread_implib "${_pthread_dll}")
		endif()
		if(NOT TARGET OBS::w32-pthreads)
			add_library(OBS::w32-pthreads SHARED IMPORTED)
			set_target_properties(OBS::w32-pthreads PROPERTIES
				IMPORTED_LOCATION "${_pthread_dll}"
				IMPORTED_IMPLIB "${_pthread_implib}")
		endif()
	endif()

	message(STATUS "FindObsSdk: development fallback (headers: "
		"${OBS_SOURCE_DIR}, binaries: ${OBS_BIN_DIR})")
endif()

find_package_handle_standard_args(ObsSdk
	REQUIRED_VARS LibObs_INCLUDE_DIR LibObs_FRONTEND_INCLUDE_DIR
		OBS_BIN_DIR
	FAIL_MESSAGE
	"OBS SDK not found. Install the OBS SDK and set CMAKE_PREFIX_PATH, or pass -DOBS_SOURCE_DIR=<obs-studio checkout> -DOBS_BIN_DIR=<dir with obs.dll> for the development fallback.")

if(ObsSdk_FOUND)
	set(ObsSdk_SDK_MODE FALSE)
endif()
