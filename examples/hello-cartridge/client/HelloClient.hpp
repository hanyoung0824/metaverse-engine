#pragma once

#include "HelloPackets.hpp"
#include "metaverse/protocol/EnginePackets.hpp"
#include "realtimenet/client/Client.hpp"

#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// hello 서버에 붙는 콘솔 클라이언트. 첫 줄은 닉네임, 그다음 줄부터는 말
// 훅과 패킷 핸들러는 메인 스레드에서 실행. 콘솔 입력은 입력 스레드가 받아 두고 onUpdate()에서 처리
class HelloClient : public realtimenet::Client
{
public:
    // configPath가 비어 있으면 실행 파일 옆의 client-config.jsonc
    explicit HelloClient(std::string configPath);

    ~HelloClient() override;

protected:
    void onUpdate() override;

    void onConnected() override;

    void onDisconnected(const realtimenet::DisconnectInfo &info) override;

    void onSessionResumed() override;

    void onSessionLost() override;

private:
    // 빈 줄이나 입력 끝에서 멈춤. 입력 끝은 빈 줄로 넘김
    void readInput();

    std::vector<std::string> takeInputLines();

    void handleInputLine(const std::string &line);

    void handleLoginResult(const metaverse::s2c::LoginResult &packet);

    void handleSaid(const hello::s2c::Said &packet);

private:
    // 로그인에 성공한 닉네임. 비어 있으면 아직 로그인 전
    std::string m_nickname;
    bool m_quitting = false;

    // 처음 접속한 뒤 시작. 첫 접속에 실패하면 입력을 기다리지 않고 끝내기 위함
    std::thread m_inputThread;
    std::mutex m_inputMutex;
    std::deque<std::string> m_inputLines;
};
