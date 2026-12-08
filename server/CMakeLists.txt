set(INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include/metaverse/server)
set(SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_library(metaverse_server STATIC
	${INCLUDE_DIR}/Database.hpp
	${INCLUDE_DIR}/EngineServer.hpp
	${INCLUDE_DIR}/User.hpp
	${INCLUDE_DIR}/UserManager.hpp
	${SOURCE_DIR}/Database.cpp
	${SOURCE_DIR}/EngineServer.cpp
	${SOURCE_DIR}/User.cpp
	${SOURCE_DIR}/UserManager.cpp
)
add_library(metaverse::server ALIAS metaverse_server)
target_include_directories(metaverse_server
	PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
	PRIVATE ${SOURCE_DIR}
)
target_compile_features(metaverse_server PUBLIC cxx_std_20)
if(MSVC)
	target_compile_options(metaverse_server PRIVATE /utf-8)
endif()
find_package(libpqxx CONFIG REQUIRED)
target_link_libraries(metaverse_server PUBLIC realtimenet::server metaverse::protocol libpqxx::pqxx)

if(METAVERSE_ENGINE_BUILD_TESTS)
	add_subdirectory(tests)
endif()
