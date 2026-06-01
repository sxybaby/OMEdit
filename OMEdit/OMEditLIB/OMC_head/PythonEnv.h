#pragma once

#include <pybind11/embed.h>
#include <memory>
#include <string>
#include <iostream>
#include <ctime>
#include <cstring>
#include <cstdio>

// Suppress visibility warnings for pybind11 types
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"
#endif

#ifdef _MSC_VER
// Correct include order: winsock2.h first, then windows.h
#include <winsock2.h>
#include <ws2tcpip.h>  // Optional, may be indirectly included by winsock2.h
#include <windows.h>   // Place windows.h last
#endif

namespace py = pybind11;

class PythonEnv {
public:
    static PythonEnv& get_instance();

    PythonEnv(const PythonEnv&) = delete;
    PythonEnv& operator=(const PythonEnv&) = delete;
    PythonEnv(PythonEnv&&) = delete;
    PythonEnv& operator=(PythonEnv&&) = delete;

    inline void init_python_interpter(const std::string conda_prefix = "");

    // send_expression - sends a string expression to the OMC and returns the result as a string
    std::string send_expression(const std::string& expr);

    // send_expression_object - sends a string expression to the OMC and returns the result as a py::object
    py::object send_expression_object(const std::string& expr, bool parsed = true);

    py::object get_oms_simulator() const;

    bool is_ready() const { return initialized && omc_session.ptr() != nullptr && oms_initialized; }

private:
    PythonEnv();
    ~PythonEnv();

    #ifndef _WIN32
    
    std::unique_ptr<py::scoped_interpreter> interpreter;
    #endif
    
    py::object omc_session;
    py::object oms_simulator;
    bool initialized = false;
    bool oms_initialized = false;
    FILE* error_log_file = nullptr;
};

inline void PythonEnv::init_python_interpter(const std::string conda_prefix) {
    error_log_file = fopen("python_env_error.log", "a");
    if (!error_log_file) {
        std::cerr << "Warning: Could not open error log file" << std::endl;
    }
    
    try {
        #ifdef _WIN32
        // Step 1: Use safe string construction
        const char* conda_base = "D:\\ProgramData\\miniconda3\\envs\\omedit";
        std::string conda_path(conda_base);
        if (!conda_prefix.empty())
            conda_path = conda_prefix;
        // Step 2: Verify the path string is correct
        if (error_log_file) {
            fprintf(error_log_file, "=== Path Verification ===\n");
            fprintf(error_log_file, "conda_path length: %zu\n", conda_path.length());
            fprintf(error_log_file, "conda_path: %s\n", conda_path.c_str());
            fflush(error_log_file);
        }
        // Step 3: Use C-style strings for environment variable setting
        if (_putenv_s("PYTHONHOME", conda_base) != 0) {
            throw std::runtime_error("Failed to set PYTHONHOME");
        }
        // Initialize buffer with zeros to prevent garbage data
        char python_path_buffer[512] = {0};
        int result = snprintf(python_path_buffer, sizeof(python_path_buffer), 
                "%s\\Lib\\site-packages;%s\\Lib", conda_base, conda_base);
        if (result < 0 || result >= sizeof(python_path_buffer)) {
            throw std::runtime_error("Python path buffer overflow");
        }
        if (_putenv_s("PYTHONPATH", python_path_buffer) != 0) {
            throw std::runtime_error("Failed to set PYTHONPATH");
        }
        // Step 4: Set the DLL search path and add DLL directories. Do not delete them, otherwise it will cause numpy import to fail.
        SetDllDirectoryA(conda_base);
        // Add critical DLL directories for Python C extensions
        std::wstring conda_base_wide(conda_base, conda_base + strlen(conda_base));
        std::wstring dlls_path_wide = conda_base_wide + L"\\DLLs";
        std::wstring lib_bin_path_wide = conda_base_wide + L"\\Library\\bin";
        AddDllDirectory(conda_base_wide.c_str());
        AddDllDirectory(dlls_path_wide.c_str());
        AddDllDirectory(lib_bin_path_wide.c_str());
        if (error_log_file) {
            fprintf(error_log_file, "Environment variables set successfully\n");
            fprintf(error_log_file, "PYTHONHOME: %s\n", std::getenv("PYTHONHOME"));
            fprintf(error_log_file, "PYTHONPATH: %s\n", std::getenv("PYTHONPATH"));
            fprintf(error_log_file, "DLL directories added: DLLs, Library\\bin\n");
            fflush(error_log_file);
        }

        _putenv_s("VTUNE_PROFILER_JIT_SUPPORT", "1");  // VTune need this to enable JIT support

        // Initialize Python interpreter using pybind11 (preserves module search paths)
        py::initialize_interpreter();
 
        if (error_log_file) {
            fprintf(error_log_file, "Python interpreter initialized successfully via pybind11\n");
            fflush(error_log_file);
        }
        #else
        // Linux: use scoped_interpreter
        interpreter = std::make_unique<py::scoped_interpreter>();
        #endif
        
        // Step 9: Verify Python environment
        py::module_ sys = py::module_::import("sys");
        py::module_ numpy = py::module_::import("numpy");
        py::object version = sys.attr("version");
        py::object executable = sys.attr("executable");
        py::object fs_encoding = sys.attr("getfilesystemencoding")();
        
        if (error_log_file) {
            fprintf(error_log_file, "Python version: %s\n", py::str(version).cast<std::string>().c_str());
            fprintf(error_log_file, "Python executable: %s\n", py::str(executable).cast<std::string>().c_str());
            fprintf(error_log_file, "Filesystem encoding: %s\n", py::str(fs_encoding).cast<std::string>().c_str());
            fflush(error_log_file);
        }
        initialized = true;
    } catch (const std::runtime_error& e) {
        // Write exception to file
        if (error_log_file) {
            // Get current time
            time_t now = time(0);
            char* time_str = ctime(&now);
            // Remove newline
            if (time_str && strlen(time_str) > 0 && time_str[strlen(time_str) - 1] == '\n') {
                time_str[strlen(time_str) - 1] = '\0';
            }
            std::string error_info = e.what();
            fprintf(error_log_file, "[%s] PythonEnv init failed: %s\n",
                    time_str ? time_str : "Unknown time", e.what());
            fflush(error_log_file);  // Flush immediately
        }
        std::cout << "init failed: " << e.what() << std::endl;
        initialized = false;
    }
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
