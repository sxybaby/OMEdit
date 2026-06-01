/*
 * This file is part of OpenModelica.
 *
 * Copyright (c) 1998-CurrentYear, Open Source Modelica Consortium (OSMC),
 * c/o Linköpings universitet, Department of Computer and Information Science,
 * SE-58183 Linköping, Sweden.
 *
 * All rights reserved.
 *
 * THIS PROGRAM IS PROVIDED UNDER THE TERMS OF GPL VERSION 3 LICENSE OR
 * THIS OSMC PUBLIC LICENSE (OSMC-PL) VERSION 1.2.
 * ANY USE, REPRODUCTION OR DISTRIBUTION OF THIS PROGRAM CONSTITUTES
 * RECIPIENT'S ACCEPTANCE OF THE OSMC PUBLIC LICENSE OR THE GPL VERSION 3,
 * ACCORDING TO RECIPIENTS CHOICE.
 */

// Platform helpers for OMEdit standalone compilation

#include <cstdlib>
#include <string>
#include <filesystem>

extern "C" {

/**
 * @brief System_openModelicaPlatform
 * Returns the platform string for MinGW environment
 * This implementation checks for actual available platform directories in OpenModelica installation
 * @return Platform string
 */
const char* System_openModelicaPlatform()
{
#if defined(__MINGW64__) || defined(__MINGW32__) || defined(_MSC_VER)
  #if defined(_WIN64)
    // Check if we can determine OpenModelica home directory
    const char* omHome = std::getenv("OPENMODELICAHOME");
    if (omHome) {
      std::string omHomeStr(omHome);
      // Check for ucrt64 directory first (official OpenModelica distribution)
      std::string ucrt64Path = omHomeStr + "/tools/msys/ucrt64";
      if (std::filesystem::exists(ucrt64Path)) {
        return "ucrt64";
      }
      // Check for mingw64 directory
      std::string mingw64Path = omHomeStr + "/tools/msys/mingw64";
      if (std::filesystem::exists(mingw64Path)) {
        return "mingw64";
      }
    }
    
    // Fallback: check compile-time definitions
    #if defined(UCRT64)
      // 64-bit MinGW environment with UCRT64
      return "ucrt64";
    #else
      // 64-bit MinGW environment - default to ucrt64 for official OpenModelica
      return "ucrt64";
    #endif
  #else
    // 32-bit MinGW environment
    return "mingw32";
  #endif
#elif defined(__linux__)
  return "linux";
#elif defined(__APPLE__)
  return "osx";
#else
  return "unknown";
#endif
}

}