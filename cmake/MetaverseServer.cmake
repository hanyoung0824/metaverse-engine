# metaverse_add_server(<실행 파일 타깃> CARTRIDGE <카트리지 라이브러리 타깃> [CONFIG <server-config.jsonc>])
# 엔진의 main()과 카트리지를 묶어 서버 실행 파일을 만듦. 카트리지를 바꾸려면 CARTRIDGE만 바꿈
# 카트리지 라이브러리는 metaverse::server를 링크하고 metaverse::createCartridge()를 정의해야 함
# CONFIG를 주면 빌드할 때마다 실행 파일 옆에 server-config.jsonc로 복사함
function(metaverse_add_server target)
	cmake_parse_arguments(PARSE_ARGV 1 ARG "" "CARTRIDGE;CONFIG" "")

	if(NOT ARG_CARTRIDGE)
		message(FATAL_ERROR "metaverse_add_server(${target}): CARTRIDGE is required")
	endif()

	add_executable(${target})
	target_link_libraries(${target} PRIVATE metaverse::server_main ${ARG_CARTRIDGE})

	if(ARG_CONFIG)
		cmake_path(ABSOLUTE_PATH ARG_CONFIG BASE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} NORMALIZE)
		add_custom_target(${target}_config ALL
			COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ARG_CONFIG} $<TARGET_FILE_DIR:${target}>/server-config.jsonc
		)
		add_dependencies(${target}_config ${target})
	endif()
endfunction()
