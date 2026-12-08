# 엔진에 끼우는 가장 작은 카트리지. 접속한 사람끼리 말을 주고받음
add_library(hello_cartridge STATIC HelloCartridge.cpp HelloPackets.hpp)
target_link_libraries(hello_cartridge PUBLIC metaverse::server)
target_include_directories(hello_cartridge PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(MSVC)
	target_compile_options(hello_cartridge PRIVATE /utf-8)
endif()

metaverse_add_server(hello_server CARTRIDGE hello_cartridge CONFIG server-config.jsonc)
