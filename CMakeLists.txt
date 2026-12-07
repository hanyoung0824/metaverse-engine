cmake_minimum_required(VERSION 3.25)
project(metaverse_engine LANGUAGES CXX)

# 층 구조: realtime-net(연결, 세션) ← server(사용자, 공간, 엔티티)
# 콘텐츠는 서버가 metaverse::server, 패킷 정의만 필요한 쪽이 metaverse::protocol을 링크
add_subdirectory(external/realtime-net)

option(METAVERSE_ENGINE_BUILD_TESTS "Build engine unit tests" ${PROJECT_IS_TOP_LEVEL})

if(METAVERSE_ENGINE_BUILD_TESTS)
	enable_testing()
endif()

add_subdirectory(protocol)
add_subdirectory(server)
