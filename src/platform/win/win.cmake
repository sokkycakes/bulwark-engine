# Bulwark engine - the Windows build (MinGW-w64, e.g. llvm-mingw).
# ISC licence, see LICENSE.
#
# Points the compiler at the POSIX shims in compat/ and includes
# compat/bw_win.h ahead of every C file; posix_win.c implements them.
# Winsock only reaches the files that include the socket headers.
set(BW_WIN_DIR ${CMAKE_CURRENT_LIST_DIR})
include_directories(BEFORE ${BW_WIN_DIR}/compat)
add_compile_definitions(BW_WIN_POSIX _WIN32_WINNT=0x0601 WINVER=0x0601 __USE_MINGW_ANSI_STDIO=1)
add_compile_options("$<$<COMPILE_LANGUAGE:C>:SHELL:-include ${BW_WIN_DIR}/compat/bw_win.h>")
set(BW_WIN_SOURCES ${BW_WIN_DIR}/posix_win.c)
set(BW_WIN_LIBS ws2_32 winmm imm32 version setupapi ole32 oleaut32 gdi32 user32 shell32 uuid cfgmgr32)
