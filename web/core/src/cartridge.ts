// 웹 페이지에 끼우는 클라이언트 카트리지. 서버의 Cartridge(.so)와 짝을 이룸
// 엔진의 웹 페이지(metaverse-engine/web)가 접속, 로그인, 닉네임, 환영 인사를 맡고, 입장한 뒤의 게임 화면만 카트리지가 그림
// 카트리지 폴더의 진입 모듈(src/index.ts)이 이 모양의 객체를 default로 내보냄
//
//   const cartridge: ClientCartridge = {
//       title: 'My Game',
//       contentProtocolVersion: 1,
//       enter({ root, user }) { root.textContent = `${user.nickname}의 방`; },
//   };
//   export default cartridge;

import type { EngineClient, EnteredUser } from './engine-client.js';

export interface CartridgeContext {
    client: EngineClient;
    user: EnteredUser;
    // 게임 화면을 그릴 자리. 비어 있는 채로 넘어옴
    root: HTMLElement;
}

export interface ClientCartridge {
    // 페이지 제목
    title: string;
    // 서버 카트리지의 getProtocolVersion()과 같아야 접속됨
    contentProtocolVersion: number;
    // 입장할 때마다 불림(닉네임을 정한 뒤, 세션이 끊겨 다시 들어온 뒤). 여기서 패킷 핸들러를 등록하고 화면을 그림
    enter(context: CartridgeContext): void | Promise<void>;
}
