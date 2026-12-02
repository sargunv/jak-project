# og_vita_link_with_gap(<target>): link a Vita executable with the toolchain's default linker
# script plus room before the data segment.
#
# vita-elf-create appends its SCE data (module info, import and export tables: about 4.6 KB for
# the runtime) to the end of the code segment, and fails with "Cannot allocate N bytes for SCE data
# at end of segment 0; segment 1 overlaps" when the code ends within N bytes of the data segment.
# The default script starts the data segment at the next 64 KB boundary after the code
# (DATA_SEGMENT_ALIGN (0x10000, 0x10000)), so whether there's room depends on the code's size,
# and any change could hit it. The script written here moves that boundary OG_VITA_SCE_DATA_ROOM
# bytes on first, so the gap is always at least that.
#
# Used by the runtime (game/CMakeLists.txt) and the test apps (vita/CMakeLists.txt).
set(OG_VITA_SCE_DATA_ROOM 0x4000)

function(og_vita_link_with_gap target)
  set(script "${CMAKE_CURRENT_BINARY_DIR}/${target}-vita.ld")
  execute_process(COMMAND "${CMAKE_LINKER}" --verbose OUTPUT_VARIABLE ld_verbose)
  string(REGEX REPLACE "^.*\n=+\n(.*)\n=+\n.*$" "\\1" ld_script "${ld_verbose}")
  string(REPLACE ". = DATA_SEGMENT_ALIGN ("
                 ". = . + ${OG_VITA_SCE_DATA_ROOM};\n  . = DATA_SEGMENT_ALIGN (" ld_script "${ld_script}")
  if(NOT ld_script MATCHES "\\. = \\. \\+ ${OG_VITA_SCE_DATA_ROOM};")
    message(FATAL_ERROR "couldn't add room before the data segment to the default linker script")
  endif()
  file(WRITE "${script}" "${ld_script}")
  target_link_options(${target} PRIVATE "-Wl,-T,${script}")
  set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${script}")
endfunction()
