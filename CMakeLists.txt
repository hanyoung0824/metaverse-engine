cmake_minimum_required(VERSION 3.25)
project(metaverse_engine LANGUAGES CXX)

# 층 구조: realtime-net(연결, 세션) ← server(사용자, 공간, 엔티티) ← 카트리지(게임 콘텐츠)
# 엔진이 main()을 갖고, 콘텐츠는 카트리지 라이브러리로 끼움: metaverse_add_server(<서버> CARTRIDGE <카트리지>)
# 카트리지는 metaverse::server, 패킷 정의만 필요한 쪽은 metaverse::protocol을 링크
add_subdirectory(external/realtime-net)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/MetaverseServer.cmake)

option(METAVERSE_ENGINE_BUILD_EXAMPLES "Build the example cartridge server" ${PROJECT_IS_TOP_LEVEL})
option(METAVERSE_ENGINE_BUILD_TESTS "Build engine unit tests" ${PROJECT_IS_TOP_LEVEL})

if(METAVERSE_ENGINE_BUILD_TESTS)
	enable_testing()
endif()

add_subdirectory(protocol)
add_subdirectory(server)

if(METAVERSE_ENGINE_BUILD_EXAMPLES)
	add_subdirectory(examples/hello-cartridge)
endif()
