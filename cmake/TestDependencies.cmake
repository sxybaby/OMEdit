# 测试依赖管理系统的脚本
# 用于验证CopyCondaDependencies.cmake是否正常工作

function(test_dependency_system)
    # 检查Windows平台
    if(NOT WIN32)
        if(CMAKE_HOST_WIN32)
            message(STATUS "检测到Windows主机平台")
            set(IS_WINDOWS TRUE)
        else()
            message(STATUS "跳过依赖测试：当前不是Windows平台")
            return()
        endif()
    else()
        set(IS_WINDOWS TRUE)
    endif()
    
    # 检查Conda环境
    if(NOT DEFINED ENV{CONDA_PREFIX})
        message(STATUS "跳过依赖测试：未检测到Conda环境")
        message(STATUS "请确保在conda环境中运行此测试")
        return()
    endif()
    
    # 检查编译器（在脚本模式下，我们假设如果有conda环境就可能是MSVC）
    set(CONDA_PREFIX $ENV{CONDA_PREFIX})
    message(STATUS "✓ 检测到Windows + Conda环境")
    message(STATUS "✓ Conda环境路径: ${CONDA_PREFIX}")
    
    # 检查conda环境路径是否正确
    if(CONDA_PREFIX MATCHES "omedit_win")
        message(STATUS "✓ 检测到正确的omedit_win环境")
    else()
        message(WARNING "注意: 当前环境名称不是omedit_win")
    endif()
    
    # 测试一些关键DLL的存在
    set(TEST_DLLS
        "PYTHON310.DLL"
        "Qt5Core_conda.dll"
        "Qt5Gui_conda.dll"
        "Qt5Widgets_conda.dll"
        "ICUIN75.DLL"
        "ICUUC75.DLL"
    )
    
    message(STATUS "正在测试关键DLL文件的存在性...")
    set(FOUND_COUNT 0)
    set(MISSING_DLLS "")
    
    foreach(DLL_NAME ${TEST_DLLS})
        # 使用我们的查找函数
        find_conda_dll(${DLL_NAME} DLL_PATH)
        if(DLL_PATH)
            message(STATUS "  ✓ 找到 ${DLL_NAME}: ${DLL_PATH}")
            math(EXPR FOUND_COUNT "${FOUND_COUNT} + 1")
        else()
            message(STATUS "  ✗ 未找到 ${DLL_NAME}")
            string(APPEND MISSING_DLLS "    ${DLL_NAME}\n")
        endif()
    endforeach()
    
    # 检查dependency.txt文件
    set(DEP_FILE "${CMAKE_SOURCE_DIR}/dependency.txt")
    if(EXISTS "${DEP_FILE}")
        file(STRINGS "${DEP_FILE}" DEP_LINES)
        list(LENGTH DEP_LINES DEP_COUNT)
        message(STATUS "✓ dependency.txt存在，包含 ${DEP_COUNT} 行")
        
        # 统计非注释行
        set(VALID_DEPS 0)
        foreach(LINE ${DEP_LINES})
            string(STRIP "${LINE}" LINE_STRIPPED)
            if(NOT LINE_STRIPPED STREQUAL "" AND NOT LINE_STRIPPED MATCHES "^#")
                math(EXPR VALID_DEPS "${VALID_DEPS} + 1")
            endif()
        endforeach()
        message(STATUS "  其中有效依赖项: ${VALID_DEPS} 个")
    else()
        message(ERROR "✗ dependency.txt文件不存在!")
    endif()
    
    # 检查CMake模块文件
    set(CMAKE_MODULE "${CMAKE_SOURCE_DIR}/cmake/CopyCondaDependencies.cmake")
    if(EXISTS "${CMAKE_MODULE}")
        message(STATUS "✓ CopyCondaDependencies.cmake模块存在")
    else()
        message(ERROR "✗ CopyCondaDependencies.cmake模块不存在!")
    endif()
    
    # 总结
    message(STATUS "")
    message(STATUS "=== 测试结果总结 ===")
    message(STATUS "环境检查: ✓ Windows + Conda")
    message(STATUS "找到的关键DLL: ${FOUND_COUNT}/${CMAKE_ARGC} 个")
    
    if(NOT MISSING_DLLS STREQUAL "")
        message(STATUS "缺失的DLL:")
        message(STATUS "${MISSING_DLLS}")
        message(STATUS "提示: 请确保在conda环境中安装了所需的包")
    endif()
    
    if(FOUND_COUNT GREATER 3)
        message(STATUS "✓ 依赖管理系统应该可以正常工作")
    else()
        message(WARNING "⚠ 缺少太多关键依赖，可能需要安装更多包")
    endif()
    
endfunction()

# 导入依赖查找函数
function(find_conda_dll DLL_NAME OUTPUT_VAR)
    if(NOT DEFINED ENV{CONDA_PREFIX})
        set(${OUTPUT_VAR} "" PARENT_SCOPE)
        return()
    endif()
    
    set(CONDA_PREFIX $ENV{CONDA_PREFIX})
    set(SEARCH_PATHS
        "${CONDA_PREFIX}/Library/bin/${DLL_NAME}"
        "${CONDA_PREFIX}/${DLL_NAME}"
        "${CONDA_PREFIX}/Scripts/${DLL_NAME}"
        "${CONDA_PREFIX}/DLLs/${DLL_NAME}"
        "${CONDA_PREFIX}/Library/lib/${DLL_NAME}"
    )
    
    foreach(SEARCH_PATH ${SEARCH_PATHS})
        if(EXISTS "${SEARCH_PATH}")
            set(${OUTPUT_VAR} "${SEARCH_PATH}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    
    set(${OUTPUT_VAR} "" PARENT_SCOPE)
endfunction()

# 导出函数供其他模块使用
if(CMAKE_SCRIPT_MODE_FILE)
    # 如果作为脚本运行，执行测试
    test_dependency_system()
endif()