# CMake consumer entry point for SDKs produced by Slate.
include("${CMAKE_CURRENT_LIST_DIR}/TurboDBTargets.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/OrmTargets.cmake")
get_filename_component(TurboDB_DRIVER_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../lib/turbodb/drivers" ABSOLUTE)
foreach(component IN LISTS TurboDB_FIND_COMPONENTS)
  if(TurboDB_FIND_REQUIRED_${component} AND NOT TurboDB_${component}_FOUND)
    set(TurboDB_FOUND FALSE)
  endif()
endforeach()
