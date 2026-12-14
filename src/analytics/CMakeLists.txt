add_library(
  klogg_analytics STATIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include/erroranalytics.h
  ${CMAKE_CURRENT_SOURCE_DIR}/include/errorchartwidget.h
  ${CMAKE_CURRENT_SOURCE_DIR}/include/erroranalyticsdock.h
  ${CMAKE_CURRENT_SOURCE_DIR}/src/erroranalytics.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/errorchartwidget.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/erroranalyticsdock.cpp
)

set_target_properties(klogg_analytics PROPERTIES AUTOMOC ON)

if(KLOGG_USE_LTO)
  set_property(TARGET klogg_analytics PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

target_include_directories(klogg_analytics PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(
  klogg_analytics
  PUBLIC project_options
         project_warnings
         klogg_logging
         Qt${QT_VERSION_MAJOR}::Core
         Qt${QT_VERSION_MAJOR}::Gui
         Qt${QT_VERSION_MAJOR}::Widgets
         Qt${QT_VERSION_MAJOR}::Concurrent
)
