cmake_minimum_required(VERSION 3.27)
project(metaverse_engine LANGUAGES CXX)

# 층 구조: realtime-net(연결, 세션) ← server(사용자, 공간, 엔티티) ← 카트리지(게임 콘텐츠)
# 엔진은 서버 실행 파일 metaverse_server 하나와 공유 라이브러리를 만들고, 콘텐츠는 카트리지 공유 라이브러리로 따로 빌드함
# 서버는 설정 파일의 "cartridge"를 보고 실행할 때 카트리지를 불러옴
# 다른 저장소의 카트리지는 함께 빌드할 폴더를 넘김: cmake --preset linux-debug -DMETAVERSE_CARTRIDGE=../marmalade-street
# 카트리지 폴더의 CMakeLists.txt는 metaverse_add_cartridge()를 부름. 패킷 정의만 필요한 쪽은 metaverse::protocol을 링크

# realtime-net 정적 라이브러리를 엔진 공유 라이브러리에 넣으므로 위치 독립 코드로 빌드
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_subdirectory(external/realtime-net)

# 서버 실행 파일, 엔진 라이브러리, cartridges/ 폴더가 놓이는 곳. 실행 파일 옆에서 카트리지를 찾음
get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(multi_config)
	set(METAVERSE_OUTPUT_DIR ${PROJECT_BINARY_DIR}/$<CONFIG>)
else()
	set(METAVERSE_OUTPUT_DIR ${PROJECT_BINARY_DIR})
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/MetaverseCartridge.cmake)

option(METAVERSE_ENGINE_BUILD_TESTS "Build engine unit tests" ${PROJECT_IS_TOP_LEVEL})

if(METAVERSE_ENGINE_BUILD_TESTS)
	enable_testing()
endif()

add_subdirectory(protocol)
add_subdirectory(server)
add_subdirectory(login)

# 함께 빌드할 카트리지 폴더. 여럿이면 ;로 구분. 상대 경로는 이 저장소 기준. 비우면 엔진만 빌드함
#   -DMETAVERSE_CARTRIDGE="../hello-cartridge;../marmalade-street"
set(METAVERSE_CARTRIDGE "" CACHE STRING "Cartridge folders to build along with the engine, separated by ; (e.g. ../marmalade-street)")

foreach(cartridge IN LISTS METAVERSE_CARTRIDGE)
	cmake_path(ABSOLUTE_PATH cartridge BASE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} NORMALIZE OUTPUT_VARIABLE cartridge_dir)

	if(NOT EXISTS ${cartridge_dir}/CMakeLists.txt)
		message(FATAL_ERROR "METAVERSE_CARTRIDGE: no CMakeLists.txt in ${cartridge_dir}")
	endif()

	cmake_path(GET cartridge_dir FILENAME cartridge_folder)
	message(STATUS "Cartridge: ${cartridge_dir}")
	add_subdirectory(${cartridge_dir} ${CMAKE_CURRENT_BINARY_DIR}/cartridge-src/${cartridge_folder})
endforeach()
