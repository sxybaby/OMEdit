if(APPLE)
  set(MACOSX_BUNDLE_ICON_FILE omedit.icns)

  # The following tells CMake where to find and install the file itself.
  set(app_icon_macos "${CMAKE_CURRENT_SOURCE_DIR}/../OMEditLIB/Resources/icons/omedit.icns")
  set_source_files_properties(${app_icon_macos} PROPERTIES
       MACOSX_PACKAGE_LOCATION "Resources")
else()
  set(app_icon_macos "")
endif()

add_executable(OMEdit WIN32 MACOSX_BUNDLE main.cpp rc_omedit.rc ${app_icon_macos})
target_link_libraries(OMEdit PRIVATE OMEditLib)

# Add Windows-specific system libraries for crash reporting and debugging
if(WIN32)
  target_link_libraries(OMEdit PRIVATE dbghelp imagehlp)
  
  # 使用智能依赖管理系统处理conda环境中的DLL依赖
  if(DEFINED ENV{CONDA_PREFIX} AND MSVC)
    # 包含依赖管理模块
    include(${CMAKE_SOURCE_DIR}/cmake/CopyCondaDependencies.cmake)
    
    # 设置自动依赖复制
    setup_conda_dependencies(OMEdit)
      
    # Copy our own DLLs if they are built as shared
    add_custom_command(TARGET OMEdit POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:OMPlotLib>"
        "$<TARGET_FILE_DIR:OMEdit>"
      COMMENT "Copying OMPlotLib.dll")
      
    # Copy omqwt DLL
    add_custom_command(TARGET OMEdit POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:omqwt>"
        "$<TARGET_FILE_DIR:OMEdit>"
      COMMENT "Copying omqwt.dll")
  endif()
endif()

if(APPLE)
  set_target_properties(OMEdit PROPERTIES MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist)
endif()

# Handle runtime DLL installation for both MINGW and MSVC
if(OM_OMEDIT_INSTALL_RUNTIME_DLLS AND (MINGW OR MSVC))
  if(MINGW)
    # Escape the environment variable path
    if(NOT DEFINED ENV{OMDEV})
      message(FATAL_ERROR "Environment variable \"OMDEV\" is not set.")
    endif()
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
      string(REPLACE "\\" "/" OMDEV_MSYS_ESCAPED "$ENV{OMDEV}\\tools\\msys")
      set(UCRT_DIR "${OMDEV_MSYS_ESCAPED}/ucrt64")
      message(STATUS "MSYS environment UCRT64: ${OMDEV}\\tools\\msys")
    else()
      message(FATAL_ERROR "No 32-bit version of UCRT available!")
    endif()
    if(NOT DEFINED ENV{MSYSTEM_PREFIX})
      message(FATAL_ERROR "Environment variable \"MSYSTEM_PREFIX\" is not set.")
    endif()
    string(REPLACE "\\" "/" MSYSTEM_PREFIX_ESCAPED "$ENV{MSYSTEM_PREFIX}")

    # Install the Qt5/Qt6 plugins directories
    message(STATUS "Installing QT${OM_QT_MAJOR_VERSION} plugins from ${MSYSTEM_PREFIX_ESCAPED}/share/qt${OM_QT_MAJOR_VERSION}/plugins/")
    install(DIRECTORY ${MSYSTEM_PREFIX_ESCAPED}/share/qt${OM_QT_MAJOR_VERSION}/plugins/    # Note the slash at the end!
            TYPE BIN)
    # Install the Qt5/Qt6 translation directories
    message(STATUS "Installing QT${OM_QT_MAJOR_VERSION} translation from ${MSYSTEM_PREFIX_ESCAPED}/share/qt${OM_QT_MAJOR_VERSION}/translations/")
    install(DIRECTORY ${MSYSTEM_PREFIX_ESCAPED}/share/qt${OM_QT_MAJOR_VERSION}/translations/    # Note the slash at the end!
            TYPE BIN)

    # TODO: This is stupid, but I can't get install with RUNTIME_DEPENDENCIES to run.
    # It needs to link to libs that are installed to ${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR},
    # but if I add that to DIRECTORIES it will throw errors on the second run.
    set(OMPLOT_LIB_DIR ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}OMPlot/OMPlot/OMPlotGUI ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}OMPlot/qwt/src)
    set(OMSIMULATOR_LIB_DIR ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}OMSimulator/src/OMSimulatorLib)
    set(OMCOMPILER_LIB_DIR ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}OMCompiler/Compiler/bin)
    set(SIMULATION_RUNTIME_LIB_DIR ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}OMCompiler/SimulationRuntime/c)
    set(GC_RUNTIME_LIB_DIR ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}OMCompiler/3rdParty/gc)
    set(RUNTIME_LIB_DIRS ${OMPLOT_LIB_DIR} ${OMSIMULATOR_LIB_DIR} ${OMCOMPILER_LIB_DIR} ${SIMULATION_RUNTIME_LIB_DIR} ${GC_RUNTIME_LIB_DIR})
    message(STATUS "install will search for OMEdit runtime dependencies in ${RUNTIME_LIB_DIRS}")

    # TODO: OMPlot should add this? Or OMEdit needs to link to it directly?
    install(FILES
            ${MSYSTEM_PREFIX_ESCAPED}/bin/Qt5OpenGL.dll
            TYPE BIN)

    # 检查CMake版本以决定使用哪种安装方式
    if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.21")
      install(TARGETS OMEdit
              RUNTIME_DEPENDENCIES
                DIRECTORIES ${MSYSTEM_PREFIX_ESCAPED}/bin ${RUNTIME_LIB_DIRS}
                PRE_EXCLUDE_REGEXES "api-ms-" "ext-ms-"
                POST_EXCLUDE_REGEXES ".*system32/.*\\.dll")
    else()
      # 对于CMake < 3.21，使用传统的安装方式
      install(TARGETS OMEdit RUNTIME DESTINATION bin)
      message(WARNING "CMake版本 ${CMAKE_VERSION} 不支持RUNTIME_DEPENDENCIES，请手动复制依赖的DLL文件")
    endif()
  elseif(MSVC AND DEFINED ENV{CONDA_PREFIX})
    # 新的MSVC + Conda支持 - 使用自动依赖复制系统
    # 主要依赖由CopyCondaDependencies.cmake处理
    
    install(TARGETS OMEdit RUNTIME DESTINATION bin)
    message(WARNING "CMake版本 ${CMAKE_VERSION} 不支持RUNTIME_DEPENDENCIES，将使用POST_BUILD复制依赖")
    
    # 添加post-build步骤来复制conda环境的关键DLL
    if(TARGET OMEdit)
      # 复制Qt相关DLL
      file(GLOB QT_DLLS "$ENV{CONDA_PREFIX}/Library/bin/Qt*.dll")
      foreach(QT_DLL ${QT_DLLS})
        add_custom_command(TARGET OMEdit POST_BUILD
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${QT_DLL}"
            "$<TARGET_FILE_DIR:OMEdit>"
          COMMENT "Copying ${QT_DLL}")
      endforeach()
      
      # 复制其他必要的DLL
      set(REQUIRED_DLLS
        "$ENV{CONDA_PREFIX}/Library/bin/zlib.dll"
        "$ENV{CONDA_PREFIX}/Library/bin/libpng16.dll"
        "$ENV{CONDA_PREFIX}/Library/bin/jpeg62.dll"
      )
      foreach(DLL ${REQUIRED_DLLS})
        if(EXISTS "${DLL}")
          add_custom_command(TARGET OMEdit POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "${DLL}"
              "$<TARGET_FILE_DIR:OMEdit>"
            COMMENT "Copying ${DLL}")
        endif()
      endforeach()
    endif()
    
              
    # 安装我们自己的DLL
    install(FILES "$<TARGET_FILE:OMPlotLib>" TYPE BIN)
    install(FILES "$<TARGET_FILE:omqwt>" TYPE BIN)
  else()
    install(TARGETS OMEdit
            BUNDLE DESTINATION ${OM_MACOS_INSTALL_BUNDLEDIR})
  endif()
else()
  install(TARGETS OMEdit
          BUNDLE DESTINATION ${OM_MACOS_INSTALL_BUNDLEDIR})
endif()