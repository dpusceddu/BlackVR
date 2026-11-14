# The functions an executable overrides, from its symbols (NM, EXE), as the X86_HOOKED_<name> definitions the game
# code's compile takes (x86_ops.h) in OUT: its strong text symbols named as recompiled functions are, sub_<address>.
# The weak ones are the stubs for the rest (x86_imports.S).
execute_process(COMMAND ${NM} --defined-only --extern-only ${EXE} OUTPUT_VARIABLE symbols RESULT_VARIABLE result)
if(result)
    message(FATAL_ERROR "${NM} could not list ${EXE}'s symbols")
endif()
string(REGEX MATCHALL "[0-9a-f]+ T sub_[0-9A-F]+" hooked "${symbols}")
set(text "#pragma once\n// the functions the executable overrides: the game code leaves them to it (x86_ops.h)\n")
foreach(line ${hooked})
    string(REGEX REPLACE "^[0-9a-f]+ T " "" name "${line}")
    string(APPEND text "#define X86_HOOKED_${name} X86_PROBE(~)\n")
endforeach()
set(old "")
if(EXISTS ${OUT})
    file(READ ${OUT} old)
endif()
# rewritten only when it changes, as the game code's every file depends on it
if(NOT old STREQUAL text)
    file(WRITE ${OUT} "${text}")
endif()
