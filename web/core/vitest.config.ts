// 테스트도 tsconfig의 paths와 같은 곳에서 패킷 형식과 엔진 패킷 정의를 읽음
import { fileURLToPath } from 'node:url';

import { defineConfig } from 'vitest/config';

export default defineConfig({
    resolve: {
        alias: {
            '@realtime-net/client': fileURLToPath(
                new URL('../../external/realtime-net/client/ts/src/index.ts', import.meta.url),
            ),
            '@metaverse/protocol': fileURLToPath(new URL('../../protocol/ts/src/index.ts', import.meta.url)),
        },
    },
});
