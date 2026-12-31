find_program(BLOOD_EXECUTABLE blood REQUIRED)

# Blood workspace members must be real directories under one root.
file(GLOB_RECURSE sources CONFIGURE_DEPENDS RELATIVE "${TOJI_VEIN_SOURCE}" "${TOJI_VEIN_SOURCE}/pdf/*.blood")
file(GLOB_RECURSE local_sources CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/lib"
  "lib/toji/*.blood" "lib/imprint/*.blood" "lib/engine/*.blood")
string(SHA256 layout "${sources};${local_sources}")
set(work "${CMAKE_CURRENT_BINARY_DIR}/vein/${layout}")
set(vein_inputs "")
foreach(source IN LISTS sources ITEMS package.lock)
  file(SHA256 "${TOJI_VEIN_SOURCE}/${source}" digest)
  string(APPEND vein_inputs "${source}:${digest}\n")
  configure_file("${TOJI_VEIN_SOURCE}/${source}" "${work}/${source}" COPYONLY)
endforeach()
foreach(source IN LISTS local_sources)
  configure_file("lib/${source}" "${work}/${source}" COPYONLY)
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TOJI_VEIN_SOURCE}/workspace.blood")
file(STRINGS "${TOJI_VEIN_SOURCE}/workspace.blood" pin REGEX "^ *toolchain:")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" blood_version "${pin}")
string(SHA256 vein_digest "${vein_inputs}")
target_compile_definitions(toji PRIVATE TOJI_BLOOD_VERSION="${blood_version}" TOJI_VEIN_SHA256="${vein_digest}")
file(CONFIGURE OUTPUT "${work}/workspace.blood" CONTENT [=[
Workspace {
@pin@
    members: ["pdf", "toji", "imprint", "engine"]
}
]=])
list(APPEND sources ${local_sources})
list(TRANSFORM sources PREPEND "${work}/")
list(APPEND sources "${work}/workspace.blood" "${work}/package.lock")
add_custom_target(test-blood
  COMMAND "${BLOOD_EXECUTABLE}" check --frozen
  COMMAND "${BLOOD_EXECUTABLE}" lint --frozen
  COMMAND "${BLOOD_EXECUTABLE}" test --frozen --engine native
  WORKING_DIRECTORY "${work}"
  VERBATIM)
add_custom_command(OUTPUT "${work}/libengine.a" "${work}/engine.h"
  COMMAND "${BLOOD_EXECUTABLE}" build engine.main --frozen --release --opt 3
    --emit staticlib -o libengine.a --emit-header engine.h
  WORKING_DIRECTORY "${work}"
  DEPENDS ${sources}
  VERBATIM)
configure_file(lib/engine/processor.mjs "${CMAKE_CURRENT_BINARY_DIR}/processor.mjs" COPYONLY)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/processor.wasm"
  COMMAND "${BLOOD_EXECUTABLE}" build engine.main --frozen --release --opt 3
    --target wasm32-unknown-unknown --emit cdylib --wasm-stack-size 4194304
    -o "${CMAKE_CURRENT_BINARY_DIR}/processor.wasm"
  WORKING_DIRECTORY "${work}"
  DEPENDS ${sources}
  VERBATIM)
add_custom_target(engine-wasm DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/processor.wasm")
target_sources(toji PRIVATE "${work}/engine.h")
target_include_directories(toji PRIVATE "${work}")
target_link_libraries(toji PRIVATE "${work}/libengine.a" ${CMAKE_DL_LIBS})
