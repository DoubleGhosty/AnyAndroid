# WebView host on WebView2 (ADR-010). WebView2.h is Microsoft's (BSD licence, third_party);
# the loader WebView2Loader.dll stays outside the repository and is found at run time.
add_library(aa_webview STATIC webview_host.cpp)
target_include_directories(aa_webview PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(aa_webview PUBLIC aa_common)
if(WIN32)
  target_include_directories(aa_webview SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/runtime/third_party/webview2)
  target_link_libraries(aa_webview PRIVATE ole32 oleaut32 shlwapi windowscodecs uuid)
endif()
