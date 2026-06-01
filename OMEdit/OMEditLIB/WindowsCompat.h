// WindowsCompat.h
#ifndef WINDOWS_COMPAT_H
#define WINDOWS_COMPAT_H

#ifdef _WIN32
// Define these before any Windows headers to prevent conflicts
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

// Prevent winsock.h from being included - force winsock2.h only
#ifndef _WINSOCKAPI_
#define _WINSOCKAPI_
#endif

// Disable common MSVC warnings for external code
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4819)  // file encoding warning
#pragma warning(disable: 4068)  // unknown pragma warning
#endif

// Include Windows socket headers in correct order
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#ifdef _MSC_VER
#pragma warning(pop)
#endif

#endif // _WIN32

#endif // WINDOWS_COMPAT_H