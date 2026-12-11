// vite.config.ts가 빌드할 때 채우는 값과 카트리지 모듈

// 구글 로그인 웹 클라이언트 ID. 비어 있으면 구글 로그인 버튼을 숨김
declare const __GOOGLE_CLIENT_ID__: string;
// 서비스 이름(SERVICE_NAME). 게임 서버 설정의 서비스 이름과 같아야 함
declare const __SERVICE_NAME__: string;
// 게임 서버 주소. 비어 있으면 같은 주소의 /ws
declare const __SERVER_URL__: string;

// 클라이언트 카트리지의 진입 모듈(CARTRIDGE_CLIENT_SOURCE_DIR/src/index.ts). 없으면 src/default-cartridge.ts
declare module '@cartridge' {
    import type { ClientCartridge } from '@metaverse/client';

    const cartridge: ClientCartridge;
    export default cartridge;
}
