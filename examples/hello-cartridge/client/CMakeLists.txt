# hello 서버에 붙는 콘솔 클라이언트
add_executable(hello_client
	main.cpp
	HelloClient.hpp
	HelloClient.cpp
)
target_include_directories(hello_client PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(hello_client PRIVATE realtimenet::client hello_protocol)
if(MSVC)
	target_compile_options(hello_client PRIVATE /utf-8)
endif()

# 실행 파일을 다시 링크하지 않아도 설정 파일이 바뀌면 복사되도록 빌드마다 확인함
add_custom_target(hello_client_config ALL
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
		${CMAKE_CURRENT_SOURCE_DIR}/client-config.jsonc $<TARGET_FILE_DIR:hello_client>/client-config.jsonc
)
add_dependencies(hello_client_config hello_client)
