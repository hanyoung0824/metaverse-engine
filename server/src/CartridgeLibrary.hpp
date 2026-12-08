#pragma once

#include "metaverse/server/Cartridge.hpp"

#include <filesystem>
#include <memory>
#include <string>

namespace metaverse
{
    // 카트리지 공유 라이브러리(.so, .dll) 하나. 지워질 때 라이브러리를 내림
    // 라이브러리 코드를 쓰는 것(카트리지, 등록한 핸들러를 가진 EngineServer)을 모두 지운 뒤에 지워야 함
    class CartridgeLibrary
    {
    public:
        CartridgeLibrary() = default;
        ~CartridgeLibrary();

        CartridgeLibrary(const CartridgeLibrary &) = delete;
        CartridgeLibrary &operator=(const CartridgeLibrary &) = delete;

        // 라이브러리를 불러오고 API 버전을 확인함. 실패하면 이유를 error에 담고 false
        bool load(const std::filesystem::path &path, std::string &error);

        // load()에 성공한 뒤에만 부름. 실패하면 nullptr
        std::unique_ptr<Cartridge> createCartridge() const;

    private:
        void *m_handle = nullptr;
        Cartridge *(*m_create)() = nullptr;
    };

    // 설정 파일의 "cartridge" 값을 라이브러리 경로로 바꿈
    // 이름(영문, 숫자, -, _)이면 실행 파일 옆의 cartridges/<이름>/<이름>.so(.dll)
    // 그 밖에는 경로로 보고, 상대 경로는 설정 파일이 있는 폴더 기준
    // 값이 비어 있으면 빈 경로
    std::filesystem::path resolveCartridgePath(const std::string &value, const std::filesystem::path &configPath);
} // namespace metaverse
