// d:\OMEdit\OMEdit\OMEditLIB\WindowsSocketFix.h
#ifndef WINDOWS_SOCKET_FIX_H
#define WINDOWS_SOCKET_FIX_H

#ifdef _WIN32
// Define these before any Windows headers
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

// Prevent winsock.h from being included
#ifndef _WINSOCKAPI_
#define _WINSOCKAPI_
#endif

// Disable MSVC warnings
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4819)  // file encoding warning
#pragma warning(disable: 4068)  // unknown pragma warning
#endif

// Include winsock2 first
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#ifdef _MSC_VER
#pragma warning(pop)
#endif

#endif // _WIN32

#endif // WINDOWS_SOCKET_FIX_H