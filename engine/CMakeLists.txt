cmake_minimum_required(VERSION 3.24)
project(PetitOrgueEngine VERSION 0.1.0 LANGUAGES C CXX)
option(PETITORGUE_SANITIZE "Instrument engine and tests with address/undefined sanitizers" OFF)
option(PETITORGUE_THREAD_SANITIZE "Instrument engine and tests with the thread sanitizer" OFF)
if(PETITORGUE_SANITIZE AND PETITORGUE_THREAD_SANITIZE)
  message(FATAL_ERROR "Address/undefined and thread sanitizers need separate builds")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(UPSTREAM "${CMAKE_CURRENT_SOURCE_DIR}/../grandorgue" CACHE PATH "Pinned GrandOrgue checkout")
find_package(PkgConfig REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(wxWidgets REQUIRED base)
include(${wxWidgets_USE_FILE})
pkg_check_modules(WAVPACK REQUIRED IMPORTED_TARGET wavpack)
pkg_check_modules(FFTW REQUIRED IMPORTED_TARGET fftw3f)
pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)
pkg_check_modules(YAML REQUIRED IMPORTED_TARGET yaml-cpp)
set(GITHUB_PROJECT GrandOrgue/grandorgue)
set(FULL_VERSION 3.18.0-headless)
set(NUM_WIN_VERSION "3,18,0")
set(HAVE_ATOMIC 1)
set(HAVE_MUTEX 1)
configure_file("${UPSTREAM}/src/core/go_defs.h.in" "${CMAKE_CURRENT_BINARY_DIR}/generated/go_defs.h")
file(GLOB_RECURSE core CONFIGURE_DEPENDS "${UPSTREAM}/src/core/*.cpp")
list(FILTER core EXCLUDE REGEX "/(GOCrashHandler|GOStdPath|GOTimer|GOSettingEnum|GOSettingNumber)\\.cpp$")
set(runtime)
foreach(dir model control modification scheduler sound/dsp-kernels sound/effects sound/interfaces
    sound/mappers sound/playing sound/processing sound/providers sound/reverb sound/tasks
    midi/elements midi/events midi/objects midi/dialog-creator combinations/model combinations/control yaml)
  file(GLOB_RECURSE parts CONFIGURE_DEPENDS "${UPSTREAM}/src/grandorgue/${dir}/*.cpp")
  list(APPEND runtime ${parts})
endforeach()
list(FILTER runtime EXCLUDE REGEX "/(GOMidiSendProxy|GOMidiWxEvent)\\.cpp$")
foreach(file config/GOAudioDeviceConfig.cpp config/GOAudioDeviceNode.cpp config/GOConfigMidiObject.cpp
    config/GODeviceNamePattern.cpp
    config/GOMidiDeviceConfig.cpp config/GOMidiDeviceConfigList.cpp config/GOPortsConfig.cpp
    loader/GOFileStore.cpp loader/GOLoaderFilename.cpp loader/cache/GOCache.cpp loader/cache/GOCacheWriter.cpp
    sound/GOSoundOrganEngine.cpp sound/GOSoundWindchestGroupTaskGrid.cpp GOKeyConvert.cpp)
  list(APPEND runtime "${UPSTREAM}/src/grandorgue/${file}")
endforeach()
set(sources ${core} ${runtime})
# Materialize this small source/header family together so quoted sibling
# includes consistently see the corrected packed-stream implementation.
set(adapted_root "${CMAKE_CURRENT_BINARY_DIR}/adapted")
file(GLOB playing CONFIGURE_DEPENDS "${UPSTREAM}/src/grandorgue/sound/playing/*.h"
  "${UPSTREAM}/src/grandorgue/sound/playing/*.cpp")
foreach(file IN LISTS playing)
  get_filename_component(name "${file}" NAME)
  set(copy "${adapted_root}/sound/playing/${name}")
  configure_file("${file}" "${copy}" COPYONLY)
  if(name MATCHES "\\.cpp$")
    list(REMOVE_ITEM sources "${file}")
    list(APPEND sources "${copy}")
  endif()
endforeach()
# Provider declarations gain preparation-only tail introspection. Materialize
# the complete sibling family so every translation unit sees one declaration.
file(GLOB providers CONFIGURE_DEPENDS "${UPSTREAM}/src/grandorgue/sound/providers/*.h"
  "${UPSTREAM}/src/grandorgue/sound/providers/*.cpp")
foreach(file IN LISTS providers)
  get_filename_component(name "${file}" NAME)
  set(copy "${adapted_root}/sound/providers/${name}")
  configure_file("${file}" "${copy}" COPYONLY)
  if(name MATCHES "\\.cpp$")
    list(REMOVE_ITEM sources "${file}")
    list(APPEND sources "${copy}")
  endif()
endforeach()
configure_file(overrides/sound/playing/GOSoundCompressionCache.h
  "${adapted_root}/sound/playing/GOSoundCompressionCache.h" COPYONLY)
configure_file(overrides/sound/playing/GOSoundStream.cpp
  "${adapted_root}/sound/playing/GOSoundStream.cpp" COPYONLY)
# Narrow, reviewed adapters for UI includes and the ODF error path. Other DSP
# and model files are built directly from the clean pinned checkout.
foreach(pair "src/core/archive/GOArchiveReader.cpp|archive/GOArchiveReader.cpp"
    "src/grandorgue/model/GOManual.cpp|model/GOManual.cpp"
    "src/grandorgue/model/GOWindchest.cpp|model/GOWindchest.cpp"
    )
  string(REPLACE "|" ";" fields "${pair}")
  list(GET fields 0 original)
  list(GET fields 1 replacement)
  list(REMOVE_ITEM sources "${UPSTREAM}/${original}")
  list(APPEND sources "overrides/${replacement}")
endforeach()
file(GLOB_RECURSE model_family CONFIGURE_DEPENDS "${UPSTREAM}/src/grandorgue/model/*.cpp"
  "${UPSTREAM}/src/grandorgue/model/*.h")
foreach(file IN LISTS model_family)
  file(RELATIVE_PATH path "${UPSTREAM}/src/grandorgue" "${file}")
  set(input "${file}")
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/overrides/${path}")
    set(input "${CMAKE_CURRENT_SOURCE_DIR}/overrides/${path}")
  endif()
  configure_file("${input}" "${adapted_root}/${path}" COPYONLY)
  if(path MATCHES "\\.cpp$")
    list(REMOVE_ITEM sources "${file}" "overrides/${path}")
    list(APPEND sources "${adapted_root}/${path}")
  endif()
endforeach()
file(GLOB task_family CONFIGURE_DEPENDS "${UPSTREAM}/src/grandorgue/sound/tasks/*.cpp"
  "${UPSTREAM}/src/grandorgue/sound/tasks/*.h")
foreach(file IN LISTS task_family)
  get_filename_component(name "${file}" NAME)
  set(copy "${adapted_root}/sound/tasks/${name}")
  configure_file("${file}" "${copy}" COPYONLY)
  if(name MATCHES "\\.cpp$")
    list(REMOVE_ITEM sources "${file}")
    list(APPEND sources "${copy}")
  endif()
endforeach()
set(runtime_adaptations core/GOMemoryPool.cpp sound/GOSoundOrganEngine.cpp scheduler/GOScheduler.cpp
  sound/tasks/GOSoundTaskBase.cpp sound/tasks/GOSoundWindchestGroupTask.cpp
  sound/tasks/GOSoundTouchTask.cpp sound/tasks/GOSoundOutputTask.cpp
  sound/providers/GOSoundProvider.cpp sound/playing/GOSoundAudioSection.cpp
  sound/playing/GOSoundSamplerPlayer.cpp sound/playing/GOSoundSamplerPool.cpp sound/playing/GOSoundPlayingFader.cpp sound/playing/GOSoundStream.cpp
  sound/tasks/GOSoundWindchestTask.cpp sound/tasks/GOSoundTremulantTask.cpp midi/elements/GOMidiSender.cpp)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS adapt_runtime.py)
foreach(path IN LISTS runtime_adaptations)
  if(path MATCHES "^core/")
    set(original "${UPSTREAM}/src/${path}")
  else()
    set(original "${UPSTREAM}/src/grandorgue/${path}")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}")
  list(REMOVE_ITEM sources "${original}" "${adapted_root}/${path}")
  list(APPEND sources "${adapted_root}/${path}")
endforeach()
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/adapt_runtime.py"
  "${UPSTREAM}" "${adapted_root}" COMMAND_ERROR_IS_FATAL ANY)
add_library(petitorgue_engine STATIC ${sources} src/Configuration.cpp src/MidiOutput.cpp src/Engine.cpp src/HostRenderer.cpp src/RuntimeContext.cpp src/InstrumentHost.cpp
    "${UPSTREAM}/submodules/ZitaConvolver/source/zita-convolver.cc")
add_library(PetitOrgue::Engine ALIAS petitorgue_engine)
target_compile_definitions(petitorgue_engine PRIVATE PETITORGUE_MODEL_RESET_API=1)
target_compile_definitions(petitorgue_engine PRIVATE PETITORGUE_PRECISE_DSP_API=4)
target_include_directories(petitorgue_engine PUBLIC include PRIVATE src "${adapted_root}" overrides
    "${UPSTREAM}/src/core" "${UPSTREAM}/src/grandorgue" "${CMAKE_CURRENT_BINARY_DIR}/generated"
    "${UPSTREAM}/src/core/archive" "${UPSTREAM}/src/grandorgue/config"
    "${UPSTREAM}/src/grandorgue/model" "${UPSTREAM}/src/grandorgue/sound"
    "${UPSTREAM}/submodules/ZitaConvolver/source")
target_link_libraries(petitorgue_engine PRIVATE ${wxWidgets_LIBRARIES}
    PkgConfig::WAVPACK PkgConfig::FFTW PkgConfig::ZLIB PkgConfig::YAML)
if(PETITORGUE_SANITIZE)
  target_compile_options(petitorgue_engine PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(petitorgue_engine PUBLIC -fsanitize=address,undefined)
endif()
if(PETITORGUE_THREAD_SANITIZE)
  target_compile_options(petitorgue_engine PUBLIC -fsanitize=thread -fno-omit-frame-pointer)
  target_link_options(petitorgue_engine PUBLIC -fsanitize=thread)
endif()
# Match upstream optimized DSP arithmetic for reference comparison.
target_compile_options(petitorgue_engine PRIVATE $<$<CONFIG:Release>:-O3;-ffast-math;-funroll-loops;-fomit-frame-pointer>)
