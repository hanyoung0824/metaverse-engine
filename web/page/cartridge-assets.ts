// 카트리지 리소스(맵, 캐릭터, 소리)를 /cartridge/assets/...로 내보내는 Vite 플러그인
// 개발 서버는 폴더에서 바로 주고, 빌드하면 dist/cartridge/assets로 복사함(스테이징은 Caddy가 그대로 줌)
import fs from 'node:fs';
import path from 'node:path';

import type { Plugin } from 'vite';

export const cartridgeAssetsPath = '/cartridge/assets/';

const contentTypes: Record<string, string> = {
    '.glb': 'model/gltf-binary',
    '.gltf': 'model/gltf+json',
    '.bin': 'application/octet-stream',
    '.png': 'image/png',
    '.jpg': 'image/jpeg',
    '.jpeg': 'image/jpeg',
    '.webp': 'image/webp',
    '.ktx2': 'image/ktx2',
    '.mp3': 'audio/mpeg',
    '.ogg': 'audio/ogg',
    '.wav': 'audio/wav',
    '.json': 'application/json',
};

// assetsDir가 비어 있으면 아무것도 하지 않음
export function cartridgeAssets(assetsDir: string): Plugin {
    let outDir = '';

    return {
        name: 'metaverse-cartridge-assets',
        configResolved(config) {
            outDir = path.resolve(config.root, config.build.outDir);
        },
        configureServer(server) {
            if (!assetsDir) {
                return;
            }

            server.middlewares.use(cartridgeAssetsPath, (request, response, next) => {
                const relative = decodeURIComponent((request.url ?? '').split('?')[0]);
                const file = path.resolve(assetsDir, `.${relative}`);

                // 폴더 밖(../)은 주지 않음
                if (!file.startsWith(assetsDir + path.sep) || !fs.statSync(file, { throwIfNoEntry: false })?.isFile()) {
                    next();
                    return;
                }

                response.setHeader('Content-Type', contentTypes[path.extname(file).toLowerCase()] ?? 'application/octet-stream');
                fs.createReadStream(file).pipe(response);
            });
        },
        closeBundle() {
            if (assetsDir && outDir) {
                fs.cpSync(assetsDir, path.join(outDir, cartridgeAssetsPath), { recursive: true });
            }
        },
    };
}
