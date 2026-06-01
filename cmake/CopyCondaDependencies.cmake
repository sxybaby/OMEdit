# 自动复制conda环境中的依赖项到输出目录
# 此脚本会在构建时自动查找并复制所需的依赖DLL文件

function(setup_conda_dependencies TARGET_NAME)
    if(NOT WIN32 OR NOT MSVC OR NOT DEFINED ENV{CONDA_PREFIX})
        return()
    endif()

    set(CONDA_PREFIX $ENV{CONDA_PREFIX})
    # 将Windows路径转换为前向斜杠以避免转义字符问题
    string(REPLACE "\\" "/" CONDA_PREFIX_FIXED "${CONDA_PREFIX}")
    string(REPLACE "\\" "/" CMAKE_SOURCE_DIR_FIXED "${CMAKE_SOURCE_DIR}")
    string(REPLACE "\\" "/" CMAKE_RUNTIME_OUTPUT_DIRECTORY_FIXED "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
    
    # 定义需要搜索的目录列表（按优先级排序）
    set(CONDA_SEARCH_DIRS
        "${CONDA_PREFIX_FIXED}/Library/bin"
        "${CONDA_PREFIX_FIXED}"
        "${CONDA_PREFIX_FIXED}/Scripts"
        "${CONDA_PREFIX_FIXED}/DLLs"
        "${CONDA_PREFIX_FIXED}/Library/lib"
    )
    
    # 创建依赖查找和复制脚本
    set(COPY_DEPS_SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/copy_conda_deps.cmake")
    
    # 生成CMake脚本内容
    file(WRITE "${COPY_DEPS_SCRIPT}" "
# 自动依赖复制脚本
# 设置CMake策略以避免警告
cmake_policy(SET CMP0007 NEW)
cmake_policy(SET CMP0010 NEW)

# 从命令行参数获取变量
if(NOT TARGET_DIR)
    message(FATAL_ERROR \"TARGET_DIR参数未设置\")
endif()

if(NOT CONDA_PREFIX)
    message(FATAL_ERROR \"CONDA_PREFIX参数未设置\")
endif()

if(NOT DEPENDENCY_FILE)
    message(FATAL_ERROR \"DEPENDENCY_FILE参数未设置\")
endif()

# Debug info (English to avoid encoding issues)
message(STATUS \"Debug info: TARGET_DIR = \${TARGET_DIR}\")
message(STATUS \"Debug info: CONDA_PREFIX = \${CONDA_PREFIX}\")
message(STATUS \"Debug info: DEPENDENCY_FILE = \${DEPENDENCY_FILE}\")

# Check if dependency file exists and print detailed info
if(EXISTS \"\${DEPENDENCY_FILE}\")
    message(STATUS \"Dependency file found!\")
else()
    message(STATUS \"Dependency file NOT found. Checking possible locations...\")
    # Try different path formats
    set(ALT_PATHS
        \"D:/OMEdit/dependency.txt\"
        \"D:\\\\OMEdit\\\\dependency.txt\"
        \"\${CMAKE_SOURCE_DIR}/dependency.txt\"
    )
    foreach(ALT_PATH \${ALT_PATHS})
        if(EXISTS \"\${ALT_PATH}\")
            message(STATUS \"Found dependency file at: \${ALT_PATH}\")
            set(DEPENDENCY_FILE \"\${ALT_PATH}\")
            break()
        else()
            message(STATUS \"Not found at: \${ALT_PATH}\")
        endif()
    endforeach()
endif()

# 定义搜索目录
set(SEARCH_DIRS
    \"\${CONDA_PREFIX}/Library/bin\"
    \"\${CONDA_PREFIX}\"
    \"\${CONDA_PREFIX}/Scripts\"
    \"\${CONDA_PREFIX}/DLLs\"
    \"\${CONDA_PREFIX}/Library/lib\"
)

# Read dependency list from dependency.txt
if(EXISTS \"\${DEPENDENCY_FILE}\")
    file(STRINGS \"\${DEPENDENCY_FILE}\" REQUIRED_DLLS)
    
    message(STATUS \"Starting to copy conda dependencies...\")
    set(COPIED_COUNT 0)
    set(MISSING_DLLS \"\")
    
    foreach(DLL_NAME IN LISTS REQUIRED_DLLS)
        # Skip empty lines and comments
        string(STRIP \"\${DLL_NAME}\" DLL_NAME)
        if(DLL_NAME STREQUAL \"\" OR DLL_NAME MATCHES \"^#\")
            continue()
        endif()
        
        set(DLL_FOUND FALSE)
        
        # Search for DLL in various directories
        foreach(SEARCH_DIR IN LISTS SEARCH_DIRS)
            set(DLL_PATH \"\${SEARCH_DIR}/\${DLL_NAME}\")
            
            if(EXISTS \"\${DLL_PATH}\")
                # Check if target file needs to be updated
                set(TARGET_PATH \"\${TARGET_DIR}/\${DLL_NAME}\")
                set(NEED_COPY TRUE)
                
                if(EXISTS \"\${TARGET_PATH}\")
                    file(TIMESTAMP \"\${DLL_PATH}\" SOURCE_TIME)
                    file(TIMESTAMP \"\${TARGET_PATH}\" TARGET_TIME)
                    if(\"\${SOURCE_TIME}\" STREQUAL \"\${TARGET_TIME}\")
                        set(NEED_COPY FALSE)
                    endif()
                endif()
                
                if(NEED_COPY)
                    # Ensure TARGET_DIR exists
                    if(NOT TARGET_DIR OR TARGET_DIR STREQUAL \"\")
                        message(FATAL_ERROR \"TARGET_DIR variable is not set or empty\")
                    endif()
                    
                    # Ensure target directory exists
                    if(NOT EXISTS \"\${TARGET_DIR}\")
                        file(MAKE_DIRECTORY \"\${TARGET_DIR}\")
                    endif()
                    
                    file(COPY \"\${DLL_PATH}\" DESTINATION \"\${TARGET_DIR}\")
                    math(EXPR COPIED_COUNT \"\${COPIED_COUNT} + 1\")
                    message(STATUS \"  Copied: \${DLL_NAME} <- \${SEARCH_DIR}\")
                endif()
                
                set(DLL_FOUND TRUE)
                break()
            endif()
        endforeach()
        
        # If DLL not found, add to missing list
        if(NOT DLL_FOUND)
            string(APPEND MISSING_DLLS \"  \${DLL_NAME}\\n\")
        endif()
    endforeach()
    
    message(STATUS \"Dependency copying completed: \${COPIED_COUNT} files copied\")
    
    # Report missing DLLs
    if(NOT MISSING_DLLS STREQUAL \"\")
        message(WARNING \"The following DLL files were not found:\\n\${MISSING_DLLS}\")
    endif()
else()
    message(WARNING \"Dependency file does not exist: \${DEPENDENCY_FILE}\")
endif()
")

    # 添加自定义命令在构建后执行依赖复制
    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} 
            -DTARGET_DIR="$<TARGET_FILE_DIR:${TARGET_NAME}>"
            -DCONDA_PREFIX="${CONDA_PREFIX_FIXED}"
            -DDEPENDENCY_FILE="${CMAKE_SOURCE_DIR_FIXED}/dependency.txt"
            -P "${COPY_DEPS_SCRIPT}"
        COMMENT "正在复制conda环境依赖项..."
        VERBATIM
    )
    
    # 为安装阶段也设置依赖复制
    install(CODE "
        set(CMAKE_INSTALL_LOCAL_ONLY TRUE)
        set(TARGET_DIR \"\${CMAKE_INSTALL_PREFIX}/bin\")
        set(CONDA_PREFIX \"${CONDA_PREFIX_FIXED}\")
        set(DEPENDENCY_FILE \"${CMAKE_SOURCE_DIR_FIXED}/dependency.txt\")
        
        execute_process(COMMAND \${CMAKE_COMMAND} 
            -DTARGET_DIR=\"\${TARGET_DIR}\"
            -DCONDA_PREFIX=\"\${CONDA_PREFIX}\"
            -DDEPENDENCY_FILE=\"\${DEPENDENCY_FILE}\"
            -P \"${COPY_DEPS_SCRIPT}\"
            RESULT_VARIABLE COPY_RESULT
        )
        
        if(NOT COPY_RESULT EQUAL 0)
            message(WARNING \"依赖复制脚本执行失败，返回值: \${COPY_RESULT}\")
        endif()
    ")
    
endfunction()

# 创建一个更智能的依赖搜索函数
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