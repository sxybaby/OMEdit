# OMCPThreads.cmake 修复版本

# This little ugly hack allows us to use linux pthreads and Window's
# PThreads4W library interchangeably without having to put if-else
# checks everywhere.
# It will use either CMake's own Threads package or, if we are building for MSVC, will use PThreads4W from
# local installation (e.g vcpkg managed or conda managed)

# If you want to use PThreads no matter the OS (even on Windows like
# 3rdParty/GC and our runtime libraries do) just link to OMCPThreads::OMCPThreads
# anywhere in OpenModelica since this file will be included in the top
# level CMakeLists.txt.

if(MSVC)
  # Try conda pthreads first, then fallback to standard threads
  if(DEFINED ENV{CONDA_PREFIX})
    # In conda environment, try to use conda's pthreads
    find_path(PTHREADS_INCLUDE_DIR pthread.h
              HINTS "$ENV{CONDA_PREFIX}/Library/include"
                    "$ENV{CONDA_PREFIX}/include"
              NO_DEFAULT_PATH)
    
    # Try multiple possible pthreads-win32 library names
    find_library(PTHREADS_LIBRARY 
                 NAMES pthread pthreads pthreadVC2 pthreadVSE2 pthreadVCE2 pthreadw32
                 HINTS "$ENV{CONDA_PREFIX}/Library/lib"
                       "$ENV{CONDA_PREFIX}/lib"
                 NO_DEFAULT_PATH)
    
    if(PTHREADS_INCLUDE_DIR AND PTHREADS_LIBRARY)
      add_library(OMCPThreads INTERFACE)
      target_include_directories(OMCPThreads INTERFACE ${PTHREADS_INCLUDE_DIR})
      target_link_libraries(OMCPThreads INTERFACE ${PTHREADS_LIBRARY})
      # Add Windows socket library for pthreads-win32
      target_link_libraries(OMCPThreads INTERFACE ws2_32)
      message(STATUS "Using conda pthreads-win32: ${PTHREADS_LIBRARY}")
    else()
      # In conda environment but no pthreads found, use standard Windows threads
      message(STATUS "No conda pthreads found, using standard Windows threads for conda+MSVC build")
      message(STATUS "PTHREADS_INCLUDE_DIR: ${PTHREADS_INCLUDE_DIR}")
      message(STATUS "PTHREADS_LIBRARY: ${PTHREADS_LIBRARY}")
      find_package(Threads REQUIRED)
      add_library(OMCPThreads INTERFACE)
      target_link_libraries(OMCPThreads INTERFACE Threads::Threads)
    endif()
  else()
    # Not in conda, try vcpkg first, then standard threads
    find_package(pthreads CONFIG)
    if(pthreads_FOUND)
      add_library(OMCPThreads INTERFACE)
      target_link_libraries(OMCPThreads INTERFACE PThreads4W::PThreads4W)
      message(STATUS "Using vcpkg pthreads")
    else()
      message(STATUS "No vcpkg pthreads found, using standard Windows threads")
      find_package(Threads REQUIRED)
      add_library(OMCPThreads INTERFACE)
      target_link_libraries(OMCPThreads INTERFACE Threads::Threads)
    endif()
  endif()
else()
  # Linux/Unix: use standard threads
  add_library(OMCPThreads INTERFACE)
  target_link_libraries(OMCPThreads INTERFACE Threads::Threads)
  target_link_libraries(OMCPThreads INTERFACE ${CMAKE_DL_LIBS})
endif()

target_compile_definitions(OMCPThreads INTERFACE OM_HAVE_PTHREADS)

add_library(OMCPThreads::OMCPThreads ALIAS OMCPThreads)