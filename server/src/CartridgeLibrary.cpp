#include "CartridgeLibrary.hpp"

#include "realtimenet/utility/ConfigPath.hpp"

#include <algorithm>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace metaverse
{
    namespace
    {
#ifdef _WIN32
        constexpr const char *librarySuffix = ".dll";

        void *openLibrary(const std::filesystem::path &path, std::string &error)
        {
            HMODULE module = LoadLibraryW(path.c_str());

            if (!module)
            {
                error = "LoadLibrary failed with error " + std::to_string(GetLastError());
            }

            return module;
        }

        void *findSymbol(void *handle, const char *name)
        {
            return reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(handle), name));
        }

        void closeLibrary(void *handle)
        {
            FreeLibrary(static_cast<HMODULE>(handle));
        }
#else
        constexpr const char *librarySuffix = ".so";

        void *openLibrary(const std::filesystem::path &path, std::string &error)
        {
            // 카트리지의 미해결 심볼은 이미 올라온 엔진 라이브러리에서 찾음. 빠진 심볼이 있으면 여기서 바로 실패함
            void *handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);

            if (!handle)
            {
                const char *message = dlerror();
                error = message ? message : "dlopen failed";
            }

            return handle;
        }

        void *findSymbol(void *handle, const char *name)
        {
            return dlsym(handle, name);
        }

        void closeLibrary(void *handle)
        {
            dlclose(handle);
        }
#endif

        bool isCartridgeName(const std::string &value)
        {
            return !value.empty() && std::all_of(value.begin(), value.end(), [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                       c == '_';
            });
        }
    } // namespace

    CartridgeLibrary::~CartridgeLibrary()
    {
        if (m_handle)
        {
            closeLibrary(m_handle);
        }
    }

    bool CartridgeLibrary::load(const std::filesystem::path &path, std::string &error)
    {
        void *handle = openLibrary(path, error);

        if (!handle)
        {
            return false;
        }

        // 데이터 포인터와 함수 포인터 변환은 dlsym, GetProcAddress가 보장함
        const auto apiVersion = reinterpret_cast<int (*)()>(findSymbol(handle, "metaverse_cartridge_api_version"));
        const auto create = reinterpret_cast<Cartridge *(*)()>(findSymbol(handle, "metaverse_create_cartridge"));

        if (!apiVersion || !create)
        {
            error = "not a cartridge (no METAVERSE_CARTRIDGE() entry point)";
            closeLibrary(handle);
            return false;
        }

        if (const int version = apiVersion(); version != cartridgeApiVersion)
        {
            error = "cartridge API version " + std::to_string(version) + " does not match the engine's " +
                    std::to_string(cartridgeApiVersion) + ", rebuild the cartridge";
            closeLibrary(handle);
            return false;
        }

        m_handle = handle;
        m_create = create;
        return true;
    }

    std::unique_ptr<Cartridge> CartridgeLibrary::createCartridge() const
    {
        return std::unique_ptr<Cartridge>(m_create ? m_create() : nullptr);
    }

    std::filesystem::path resolveCartridgePath(const std::string &value, const std::filesystem::path &configPath)
    {
        if (value.empty())
        {
            return {};
        }

        if (isCartridgeName(value))
        {
            return realtimenet::resolveConfigPath("", "cartridges") / value / (value + librarySuffix);
        }

        const std::filesystem::path path(std::u8string(value.begin(), value.end()));
        return path.is_absolute() ? path : configPath.parent_path() / path;
    }
} // namespace metaverse
