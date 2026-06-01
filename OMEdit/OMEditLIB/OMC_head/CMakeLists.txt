#find Python and pybind
find_package(Python3 REQUIRED COMPONENTS Interpreter Development)
find_package(pybind11 REQUIRED)

set(OMC_SRC
  OMCProxy.cpp
  OpenModelicaScriptingAPIQt.cpp
  PythonEnv.cpp
  PythonQtConverter.cpp
)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

add_library(OMClib ${OMC_SRC})
add_library(omedit::omclib ALIAS OMClib)

target_compile_definitions(OMClib PRIVATE 
  DISABLE_META_MODELICA
  OM_DISABLE_ANIMA
  OM_DISABLE_DEBUG
  WITHOUT_OSG
)

target_include_directories(OMClib PRIVATE 
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_BINARY_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/..
  ${CMAKE_CURRENT_SOURCE_DIR}/../SimulationRuntime/c
  ${CMAKE_CURRENT_SOURCE_DIR}/../SimulationRuntime/c/util
)
if(WIN32)
  target_include_directories(OMClib PRIVATE "$ENV{CONDA_PREFIX}/include" "$ENV{CONDA_PREFIX}/Library/include")
else()
  target_include_directories(OMClib PRIVATE "$ENV{CONDA_PREFIX}/include")
endif()

#link to Python and pybind
target_link_libraries(OMClib PUBLIC Python3::Python)
target_link_libraries(OMClib PUBLIC pybind11::embed)

target_link_libraries(OMClib PUBLIC Qt${OM_QT_MAJOR_VERSION}::Widgets)
target_link_libraries(OMClib PUBLIC Qt${OM_QT_MAJOR_VERSION}::Xml)
target_link_libraries(OMClib PUBLIC Qt${OM_QT_MAJOR_VERSION}::Network)
if (OM_OMEDIT_ENABLE_QTWEBENGINE OR OM_QT_MAJOR_VERSION VERSION_GREATER_EQUAL 6)
  target_link_libraries(OMClib PUBLIC Qt${OM_QT_MAJOR_VERSION}::WebEngineWidgets)
  target_compile_definitions(OMClib PUBLIC OM_OMEDIT_ENABLE_QTWEBENGINE)
else ()
  target_link_libraries(OMClib PUBLIC Qt${OM_QT_MAJOR_VERSION}::WebKitWidgets)
endif ()

