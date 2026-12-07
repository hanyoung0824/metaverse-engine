# metaverse-engine

Claude Code로 구현해 나가는 웹 메타버스 엔진입니다. 브라우저에서 바로 접속하고, 저사양 기기에서도 돌아가는 것을 목표로 합니다.
네트워크는 [realtime-net](https://github.com/hanyoung0824/realtime-net) 위에서 동작합니다.

현재는 구조를 정하는 단계이며, 코드는 realtime-net의 TypeScript 클라이언트가 준비된 뒤 추가합니다.

## 구성 (계획)

```
third_party/realtime-net/  네트워크 계층 (git submodule)
engine/    메타버스 엔진. 특정 월드나 아이템을 모르는 공통 기능
           - 서버 (C++): 공간, 엔티티, 틱 루프, AOI, 이동 동기화, 확장 지점
           - 클라이언트 (TypeScript): 장면 동기화, 보간과 예측, 입력, 카메라, 아바타
           - 기본 UI: 채팅창, 이름표, 접속 상태, 로딩, 설정, 모바일 조작
content/   콘텐츠. engine 위에 월드, 아이템, 규칙, 서비스 화면을 얹은 실제 서비스
```

`engine/`은 `content/`를 참조하지 않습니다. 경계가 안정되면 `content/`를 별도 저장소로 분리합니다.

## 받기

realtime-net을 서브모듈로 포함하므로 `--recursive`로 클론합니다.

```
git clone --recursive https://github.com/hanyoung0824/metaverse-engine.git
```

## 기술

- 서버: C++, realtime-net (WebSocket, WebTransport 예정)
- 클라이언트: TypeScript, Vite, 3D 라이브러리 (Babylon.js 또는 three.js, 미정)
