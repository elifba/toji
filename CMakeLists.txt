cmake_minimum_required(VERSION 3.25)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" toji_version)
string(STRIP "${toji_version}" toji_version)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
project(toji VERSION ${toji_version} LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
option(TOJI_LINT "Run C++ formatting and clang-tidy checks" ON)
option(TOJI_SANITIZE "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(TOJI_WERROR "Treat C++ compiler warnings as errors" OFF)
set(TOJI_QPDF_SOURCE "" CACHE PATH "Local checkout of QPDF 12.4.3")

if(TOJI_SANITIZE)
  if(EMSCRIPTEN)
    message(FATAL_ERROR "Use the native sanitize preset for ASan/UBSan")
  endif()
  if(NOT TOJI_QPDF_SOURCE)
    message(FATAL_ERROR "Set TOJI_QPDF_SOURCE for the sanitize build")
  endif()
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

if(TOJI_QPDF_SOURCE)
  find_package(Git REQUIRED)
  execute_process(COMMAND ${GIT_EXECUTABLE} -C ${TOJI_QPDF_SOURCE} rev-parse HEAD
    OUTPUT_VARIABLE qpdf_revision OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  if(NOT qpdf_revision STREQUAL "ef1d5e746fff340928cbc8ee4dffe82074abbbc7")
    message(FATAL_ERROR "Toji requires the pinned QPDF 12.4.3 revision")
  endif()
  execute_process(COMMAND ${GIT_EXECUTABLE} -C ${TOJI_QPDF_SOURCE} status --porcelain
    OUTPUT_VARIABLE qpdf_changes OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  if(qpdf_changes)
    message(FATAL_ERROR "The pinned QPDF checkout must have no local changes")
  endif()
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
  set(BUILD_DOC OFF CACHE BOOL "" FORCE)
  set(USE_IMPLICIT_CRYPTO OFF CACHE BOOL "" FORCE)
  set(REQUIRE_CRYPTO_NATIVE ON CACHE BOOL "" FORCE)
  add_subdirectory(${TOJI_QPDF_SOURCE} qpdf EXCLUDE_FROM_ALL)
  add_library(qpdf::libqpdf ALIAS libqpdf)
else()
  if(EMSCRIPTEN)
    message(FATAL_ERROR "Set TOJI_QPDF_SOURCE for the WASM build")
  endif()
  find_package(qpdf 12.4.3 EXACT CONFIG REQUIRED)
endif()

set(processor_sources lib/src/content.cpp lib/src/processor.cpp lib/src/recipe.cpp
  lib/src/processor/document.cpp lib/src/processor/style.cpp lib/src/processor/traverse.cpp lib/src/processor/compose.cpp
  lib/src/processor/outline.cpp lib/src/processor/preview.cpp)
add_library(contract lib/src/contract.cpp)
target_compile_features(contract PUBLIC cxx_std_20)
target_include_directories(contract PUBLIC lib/src)
target_link_libraries(contract PUBLIC qpdf::libqpdf)
if(TOJI_QPDF_SOURCE AND ZLIB_H_PATH AND ZLIB_LIB_PATH)
  target_include_directories(contract PRIVATE ${ZLIB_H_PATH})
  target_link_libraries(contract PRIVATE ${ZLIB_LIB_PATH})
else()
  find_package(ZLIB REQUIRED)
  target_link_libraries(contract PRIVATE ZLIB::ZLIB)
endif()

add_library(processor ${processor_sources})
target_link_libraries(processor PUBLIC contract)
add_library(wasm_boundary OBJECT lib/src/wasm.cpp)
target_compile_features(wasm_boundary PRIVATE cxx_std_20)
target_link_libraries(wasm_boundary PRIVATE qpdf::libqpdf)
set(toji_sources lib/src/contract.cpp ${processor_sources} lib/src/wasm.cpp)
set(toji_targets contract processor wasm_boundary)
include(CTest)

if(EMSCRIPTEN)
  if(TOJI_LINT)
    message(FATAL_ERROR "Run clang-tidy with the native preset before building WASM")
  endif()
  get_filename_component(emscripten_directory ${CMAKE_CXX_COMPILER} DIRECTORY)
  set(emscripten_version_file "${emscripten_directory}/emscripten-version.txt")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${emscripten_version_file}")
  file(READ "${emscripten_version_file}" emscripten_version)
  string(STRIP "${emscripten_version}" emscripten_version)
  if(NOT emscripten_version STREQUAL "\"7.0.5\"")
    message(FATAL_ERROR "Toji requires Emscripten 7.0.5")
  endif()
  add_executable(toji $<TARGET_OBJECTS:wasm_boundary>)
  target_link_libraries(toji PRIVATE processor)
  set_target_properties(toji PROPERTIES OUTPUT_NAME processor SUFFIX .mjs)
  set(wasm_provenance "${CMAKE_CURRENT_SOURCE_DIR}/lib/wasm-provenance.cmake")
  set_property(TARGET toji APPEND PROPERTY LINK_DEPENDS "${wasm_provenance}" "${emscripten_version_file}")
  add_custom_command(TARGET toji POST_BUILD
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/processor-provenance.json"
    COMMAND ${CMAKE_COMMAND} "-DEMSCRIPTEN_VERSION=${emscripten_version}" -P "${wasm_provenance}"
    WORKING_DIRECTORY "$<TARGET_FILE_DIR:toji>"
    VERBATIM)
  target_link_options(toji PRIVATE
    --no-entry --use-port=zlib --use-port=libjpeg
    -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=1073741824 -sSTACK_SIZE=1048576
    -sMODULARIZE=1 -sEXPORT_ES6=1 -sENVIRONMENT=web,worker,node -sFILESYSTEM=0
    -sEXPORTED_RUNTIME_METHODS=HEAPU8
    "-sEXPORTED_FUNCTIONS=[\"_malloc\",\"_free\",\"_toji_read\",\"_toji_describe\",\"_toji_fingerprint\",\"_toji_reference\",\"_toji_check_recipe_input\",\"_toji_style\",\"_toji_reset\",\"_toji_extract\",\"_toji_preview\",\"_toji_close\",\"_toji_result\",\"_toji_size\",\"_toji_status\",\"_toji_input\",\"_toji_clear_inputs\",\"_toji_compose\",\"_toji_recipe_inputs\",\"_toji_resolve_recipe\",\"_toji_provenance\",\"_toji_provenance_size\"]")
else()
  # SVG discovery stays available when QPDF uses explicit dependency archive paths.
  find_program(SVG_PKG_CONFIG_EXECUTABLE pkg-config REQUIRED)
  set(PKG_CONFIG_EXECUTABLE ${SVG_PKG_CONFIG_EXECUTABLE})
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SVG REQUIRED IMPORTED_TARGET cairo librsvg-2.0 libxml-2.0)
  pkg_check_modules(FONT_CACHE REQUIRED IMPORTED_TARGET pangocairo fontconfig)
  set(imprinter_sources lib/src/imprinter/svg.cpp)
  add_library(imprinter OBJECT ${imprinter_sources})
  target_compile_features(imprinter PRIVATE cxx_std_20)
  target_include_directories(imprinter PRIVATE lib/src)
  target_link_libraries(imprinter PRIVATE PkgConfig::SVG)
  set(TOJI_VEIN_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../vein" CACHE PATH "Vein source checkout")
  set(cli_sources lib/src/imprinter.cpp cli/src/main.cpp cli/src/command.cpp cli/src/session.cpp cli/src/command/describe.cpp cli/src/command/profiles.cpp
    cli/src/command/verify.cpp
    cli/src/command/style.cpp cli/src/command/reset.cpp cli/src/command/extract.cpp cli/src/command/compose.cpp cli/src/command/recipe.cpp
    cli/src/command/imprint.cpp cli/src/command/version.cpp)
  add_executable(toji ${cli_sources})
  include(lib/vein.cmake)
  target_compile_definitions(toji PRIVATE TOJI_VERSION="${PROJECT_VERSION}")
  target_include_directories(toji PRIVATE cli/src)
  target_link_libraries(toji PRIVATE imprinter contract PkgConfig::FONT_CACHE PkgConfig::SVG)
  list(APPEND toji_sources ${imprinter_sources} ${cli_sources})
  list(APPEND toji_targets imprinter toji)
  if(TOJI_LINT)
    find_program(CLANG_FORMAT_EXECUTABLE clang-format REQUIRED)
    set(format_sources ${toji_sources} lib/test/wasm_test.cpp lib/src/processor.hh lib/src/contract.hh lib/src/content.hh
      lib/src/pipeline.hh lib/src/imprinter.hh lib/src/recipe.hh lib/src/imprinter/internal.hh
      lib/src/processor/engine.hh cli/src/command.hh cli/src/session.hh)
    add_custom_target(format
      COMMAND ${CLANG_FORMAT_EXECUTABLE} -i ${format_sources}
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
      COMMENT "Format Toji C++ sources"
      VERBATIM)
    add_custom_target(format-check ALL
      COMMAND ${CLANG_FORMAT_EXECUTABLE} --dry-run --Werror ${format_sources}
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
      COMMENT "Check Toji C++ formatting"
      VERBATIM)
  endif()
endif()

if(BUILD_TESTING)
  find_program(BUNDLE_EXECUTABLE bundle REQUIRED)
  if(EMSCRIPTEN)
    set(TOJI_NATIVE_CLI "${CMAKE_CURRENT_SOURCE_DIR}/.local/var/cpp/build/native/toji" CACHE FILEPATH "Native CLI for parity tests")
    set(test_names parity)
    set(test_environment "TOJI_CLI=${TOJI_NATIVE_CLI};TOJI_WASM=$<TARGET_FILE:toji>")
  else()
    set(test_names contract imprinter cli inspector package)
    set(test_environment "TOJI_CLI=$<TARGET_FILE:toji>")
    if(TOJI_SANITIZE)
      string(APPEND test_environment ";UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
    endif()
    add_executable(wasm_test lib/test/wasm_test.cpp $<TARGET_OBJECTS:wasm_boundary>)
    target_compile_features(wasm_test PRIVATE cxx_std_20)
    target_link_libraries(wasm_test PRIVATE processor)
    list(APPEND toji_sources lib/test/wasm_test.cpp)
    list(APPEND toji_targets wasm_test)
    add_test(NAME wasm COMMAND wasm_test)
    if(TOJI_SANITIZE)
      set_tests_properties(wasm PROPERTIES ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
    endif()
  endif()
  if(DEFINED ENV{BUNDLE_PATH})
    set(test_bundle_path "$ENV{BUNDLE_PATH}")
  else()
    set(test_bundle_path "${CMAKE_CURRENT_SOURCE_DIR}/.local/var/ruby")
  endif()
  if(DEFINED ENV{BUNDLE_APP_CONFIG})
    set(test_bundle_config "$ENV{BUNDLE_APP_CONFIG}")
  else()
    set(test_bundle_config "${test_bundle_path}")
  endif()
  foreach(name IN LISTS test_names)
    add_test(NAME ${name} COMMAND ${BUNDLE_EXECUTABLE} exec rake
      --rakefile ${CMAKE_CURRENT_SOURCE_DIR}/Rakefile test:${name})
    set_tests_properties(${name} PROPERTIES
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
      ENVIRONMENT "${test_environment};BUNDLE_PATH=${test_bundle_path};BUNDLE_APP_CONFIG=${test_bundle_config}"
      RUN_SERIAL TRUE)
  endforeach()
endif()

foreach(target IN LISTS toji_targets)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  if(TOJI_WERROR)
    target_compile_options(${target} PRIVATE -Werror)
  endif()
  if(EMSCRIPTEN)
    target_compile_options(${target} PRIVATE -fwasm-exceptions)
  elseif(NOT TOJI_SANITIZE)
    target_compile_options(${target} PRIVATE -fstack-protector-strong)
    if(NOT CMAKE_CXX_FLAGS MATCHES "_FORTIFY_SOURCE" AND NOT "$ENV{CXXFLAGS}" MATCHES "_FORTIFY_SOURCE")
      target_compile_options(${target} PRIVATE $<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:-D_FORTIFY_SOURCE=2>)
    endif()
  endif()
endforeach()
if(NOT EMSCRIPTEN AND NOT TOJI_SANITIZE AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_link_options(toji PRIVATE -Wl,-z,relro,-z,now -Wl,-z,noexecstack)
endif()

if(TOJI_LINT)
  find_program(CLANG_TIDY_EXECUTABLE clang-tidy REQUIRED)
  foreach(target IN LISTS toji_targets)
    add_dependencies(${target} format-check)
    set_target_properties(${target} PROPERTIES CXX_CLANG_TIDY "${CLANG_TIDY_EXECUTABLE}")
  endforeach()
  add_custom_target(lint
    COMMAND ${CLANG_TIDY_EXECUTABLE} -p ${CMAKE_BINARY_DIR} ${toji_sources}
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Run clang-tidy on all Toji C++ sources"
    VERBATIM)
  add_dependencies(lint format-check)
endif()
