# Patch step for the fetched webview sources (see CMakeLists.txt): removes a leftover debug
# printf from the WebView2 backend, which writes " foobar" to stdout each time a sign-in window
# opens. Runs in the webview source directory; running it again changes nothing.
set(target "core/include/webview/detail/backends/win32_edge.hh")
if(NOT EXISTS "${target}")
  return()
endif()
file(READ "${target}" content)
string(REPLACE "printf(\" foobar\\n\");" "" patched "${content}")
if(NOT patched STREQUAL content)
  file(WRITE "${target}" "${patched}")
  message(STATUS "webview: removed the debug print from ${target}")
endif()
