// 엔진 웹 페이지. 접속, 로그인, 닉네임, 환영 인사를 맡고, 입장한 뒤의 게임 화면은 클라이언트 카트리지가 그림
// 설정은 환경 변수나 deploy/dev/.env(저장소에 올리지 않음, .env.example 참고)에서 읽음. 스테이징은 docker/web.Dockerfile이 넘김
//   CARTRIDGE_CLIENT_SOURCE_DIR  클라이언트 카트리지 폴더(src/index.ts가 있는 곳). 상대 경로는 deploy/dev 기준. 없으면 빈 카트리지
//   CARTRIDGE_ASSETS_DIR         카트리지 리소스 폴더(맵, 캐릭터, 소리). 페이지에서 /cartridge/assets/...로 읽음. 없으면 내보내지 않음
//   GOOGLE_LOGIN_CLIENT_ID       구글 로그인 웹 클라이언트 ID. 없으면 구글 로그인을 숨김
//   SERVICE_NAME                 이 페이지가 붙는 서비스 이름. 로그인 API 서버에서 이 서비스용 입장권을 받음
//   WEB_ADDRESS, WEB_PORT        개발 서버를 열 주소와 포트. 없으면 127.0.0.1, 5173
//   SERVER_URL            게임 서버 주소. 없으면 같은 주소의 /ws
// 이 값들은 빌드한 JS에 그대로 들어가 누구나 볼 수 있음. 비밀 값을 넣지 않음
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import { defineConfig, loadEnv } from 'vite';

import { cartridgeAssets } from './cartridge-assets.ts';

const engineRoot = fileURLToPath(new URL('../..', import.meta.url));
const engineClient = path.join(engineRoot, 'web/client');
const engineWorld = path.join(engineRoot, 'web/world');
const engineProtocol = path.join(engineRoot, 'protocol/ts');
const realtimeNetClient = path.join(engineRoot, 'external/realtime-net/client/ts');
const devConfig = path.join(engineRoot, 'deploy/dev');

export default defineConfig(({ mode }) => {
    // 접두사 없이 모든 값을 읽음(.env와 환경 변수). 페이지에는 아래 define으로 넘긴 값만 들어감
    const env = loadEnv(mode, devConfig, '');
    const cartridgeClient = env.CARTRIDGE_CLIENT_SOURCE_DIR ? path.resolve(devConfig, env.CARTRIDGE_CLIENT_SOURCE_DIR) : '';
    const cartridgeEntry = cartridgeClient
        ? path.join(cartridgeClient, 'src/index.ts')
        : fileURLToPath(new URL('./src/default-cartridge.ts', import.meta.url));
    const cartridgeAssetsDir = env.CARTRIDGE_ASSETS_DIR ? path.resolve(devConfig, env.CARTRIDGE_ASSETS_DIR) : '';

    return {
        envDir: false,
        plugins: [cartridgeAssets(cartridgeAssetsDir)],
        define: {
            __GOOGLE_CLIENT_ID__: JSON.stringify(env.GOOGLE_LOGIN_CLIENT_ID ?? ''),
            __SERVICE_NAME__: JSON.stringify(env.SERVICE_NAME ?? ''),
            __SERVER_URL__: JSON.stringify(env.SERVER_URL ?? ''),
        },
        resolve: {
            alias: {
                '@cartridge': cartridgeEntry,
                // 카트리지도 같은 엔진 클라이언트 라이브러리를 쓰도록 소스를 직접 가리킴
                '@metaverse/client': path.join(engineClient, 'src/index.ts'),
                // 3D 월드. Babylon.js는 web/world/node_modules에서 읽음
                '@metaverse/world': path.join(engineWorld, 'src/index.ts'),
                // 엔진 패킷 정의와 realtime-net 패킷 형식. @metaverse/client가 가져다 씀
                '@metaverse/protocol': path.join(engineProtocol, 'src/index.ts'),
                '@realtime-net/client': path.join(realtimeNetClient, 'src/index.ts'),
            },
        },
        server: {
            // 구글 콘솔의 "승인된 JavaScript 원본"에 이 페이지 주소가 있어야 구글 로그인이 됨
            host: env.WEB_ADDRESS || '127.0.0.1',
            port: Number(env.WEB_PORT || 5173),
            strictPort: true,
            fs: { allow: ['.', engineClient, engineWorld, engineProtocol, realtimeNetClient, ...(cartridgeClient ? [cartridgeClient] : [])] },
            // VS Code 터널(https://<id>-5173.<region>.devtunnels.ms)로 열 때
            allowedHosts: ['.devtunnels.ms'],
            // 게임 서버 WebSocket을 /ws로, 로그인 API 서버(login-api/) API를 /auth로 받아 넘김. 스테이징은 docker/Caddyfile이 같은 일을 함
            // 로그인 쿠키는 이 페이지와 같은 주소의 /auth에만 붙으므로 로그인 API 서버도 같은 주소로 넘겨야 함
            proxy: {
                '/ws': { target: 'ws://127.0.0.1:12345', ws: true },
                '/auth': { target: 'http://127.0.0.1:8080' },
            },
        },
    };
});
