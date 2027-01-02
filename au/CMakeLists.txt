cmake_minimum_required(VERSION 3.24)
project(PetitOrgueAudioUnit VERSION 0.1.2 LANGUAGES C CXX OBJCXX)
if(NOT APPLE)
  message(FATAL_ERROR "The Audio Unit prototype requires macOS")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_subdirectory(../engine "${CMAKE_BINARY_DIR}/engine")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_library(PetitOrgueAU MODULE src/AudioUnit.cpp src/Editor.mm src/ConsoleView.mm)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/build_provenance.py" --list
  OUTPUT_VARIABLE _source_inputs OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
string(REPLACE "\n" ";" _source_inputs "${_source_inputs}")
set_property(TARGET PetitOrgueAU APPEND PROPERTY LINK_DEPENDS ${_source_inputs})
set_property(TARGET PetitOrgueAU APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/package_bundle.py")
set_property(TARGET PetitOrgueAU APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/macos_compatibility.py")
set_property(TARGET PetitOrgueAU APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/dependencies.json")
set_property(TARGET PetitOrgueAU APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE" "${CMAKE_CURRENT_SOURCE_DIR}/../engine/UPSTREAM_AUTHORS")
set_source_files_properties(src/Editor.mm src/ConsoleView.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_include_directories(PetitOrgueAU PRIVATE include src)
target_link_libraries(PetitOrgueAU PRIVATE PetitOrgue::Engine "-framework AudioToolbox" "-framework CoreFoundation" "-framework AppKit" "-framework UniformTypeIdentifiers")
target_link_options(PetitOrgueAU PRIVATE "-Wl,-exported_symbol,_PetitOrgueFactory")
set_target_properties(PetitOrgueAU PROPERTIES BUNDLE TRUE BUNDLE_EXTENSION component
  OUTPUT_NAME PetitOrgue PREFIX "" MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in")
add_custom_command(TARGET PetitOrgueAU POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:PetitOrgueAU>/Resources"
  COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE" "$<TARGET_BUNDLE_CONTENT_DIR:PetitOrgueAU>/Resources/LICENSE"
  COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/../engine/UPSTREAM_AUTHORS" "$<TARGET_BUNDLE_CONTENT_DIR:PetitOrgueAU>/Resources/UPSTREAM_AUTHORS"
  COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/../engine/LICENSE" "$<TARGET_BUNDLE_CONTENT_DIR:PetitOrgueAU>/Resources/GRANDORGUE_LICENSE"
  COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/../grandorgue/submodules/ZitaConvolver/COPYING" "$<TARGET_BUNDLE_CONTENT_DIR:PetitOrgueAU>/Resources/ZITACONVOLVER_LICENSE"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/build_provenance.py" --bundle "$<TARGET_BUNDLE_DIR:PetitOrgueAU>" --build-dir "${CMAKE_BINARY_DIR}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/package_bundle.py" "$<TARGET_BUNDLE_DIR:PetitOrgueAU>" "--deployment-target=${CMAKE_OSX_DEPLOYMENT_TARGET}" "--dependency-prefix=${PETITORGUE_DEPENDENCY_PREFIX}" "$<$<OR:$<BOOL:${PETITORGUE_SANITIZE}>,$<BOOL:${PETITORGUE_THREAD_SANITIZE}>>:--sanitizer>")
