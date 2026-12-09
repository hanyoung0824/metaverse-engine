// 클라이언트 카트리지가 쓰는 3D 월드. Babylon.js로 맵과 아바타를 그리고, 키보드, 터치 조이스틱, 바닥 누르기로 움직이고, 위치를 서버와 맞춤
// 위치 동기화 상태는 @metaverse/client의 client.world(WorldClient)가 갖고, 여기는 그걸 그리기만 함
// 서버 카트리지가 EngineServer::enableWorld()로 월드를 켜야 아바타가 나옴
//
//   import { createWorld } from '@metaverse/world';
//
//   const cartridge: ClientCartridge = {
//       title: '...',
//       contentProtocolVersion: 1,
//       async enter({ client, user, root }) {
//           await createWorld({
//               client, user, root,
//               map: '/cartridge/assets/maps/town.glb',
//               avatar: { url: '/cartridge/assets/characters/hero.glb' },
//               sounds: { footsteps: ['/cartridge/assets/audio/step.mp3'], bgm: '/cartridge/assets/audio/theme.mp3' },
//           });
//       },
//   };

import type { WorldOptions } from './options.js';
import { WorldView } from './world-view.js';

export { Avatar } from './avatar.js';
export type { AvatarModel, WorldOptions, WorldSounds } from './options.js';
export { WorldView } from './world-view.js';

// enter()가 다시 불리면(세션이 끊겼다 새로 들어옴) 이전 화면을 치우고 새로 만듦
let current: WorldView | null = null;

export async function createWorld(options: WorldOptions): Promise<WorldView> {
    current?.dispose();
    const view = new WorldView(options);
    current = view;

    try {
        await view.start();
    } catch (error) {
        view.dispose();
        throw error;
    }

    return view;
}
