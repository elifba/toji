find_program(BLOOD_EXECUTABLE blood REQUIRED)

# Blood workspace members must be real directories under one root.
file(GLOB_RECURSE sources CONFIGURE_DEPENDS RELATIVE "${TOJI_VEIN_SOURCE}" "${TOJI_VEIN_SOURCE}/pdf/*.blood")
string(SHA256 layout "${sources}")
set(work "${CMAKE_CURRENT_BINARY_DIR}/vein/${layout}")
foreach(source IN LISTS sources ITEMS package.lock)
  configure_file("${TOJI_VEIN_SOURCE}/${source}" "${work}/${source}" COPYONLY)
endforeach()
foreach(source IN ITEMS main.blood package.blood)
  configure_file("lib/imprint/${source}" "${work}/imprint/${source}" COPYONLY)
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TOJI_VEIN_SOURCE}/workspace.blood")
file(STRINGS "${TOJI_VEIN_SOURCE}/workspace.blood" pin REGEX "^ *toolchain:")
file(CONFIGURE OUTPUT "${work}/workspace.blood" CONTENT [=[
Workspace {
@pin@
    members: ["pdf", "imprint"]
}
]=])
list(TRANSFORM sources PREPEND "${work}/")
add_custom_command(OUTPUT "${work}/libimprint.a" "${work}/imprint.h"
  COMMAND "${BLOOD_EXECUTABLE}" build imprint.main --frozen --release --opt 3
    --emit staticlib -o libimprint.a --emit-header imprint.h
  WORKING_DIRECTORY "${work}"
  DEPENDS ${sources} "${work}/workspace.blood" "${work}/package.lock"
    "${work}/imprint/package.blood" "${work}/imprint/main.blood"
  VERBATIM)
target_sources(imprinter PRIVATE "${work}/imprint.h")
target_include_directories(imprinter PRIVATE "${work}")
target_compile_definitions(imprinter PRIVATE TOJI_VEIN)
target_link_libraries(imprinter PRIVATE "${work}/libimprint.a" ${CMAKE_DL_LIBS})
