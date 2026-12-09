// 클라이언트 카트리지를 정하지 않았을 때(.env에 CARTRIDGE_CLIENT가 없음) 쓰는 빈 카트리지
// 접속과 로그인만 확인할 수 있음. 콘텐츠 프로토콜 버전 1인 서버 카트리지(예: hello-cartridge)에 붙음
import type { ClientCartridge } from '@metaverse/client';

const cartridge: ClientCartridge = {
    title: 'metaverse-engine',
    contentProtocolVersion: 1,
    enter() {},
};

export default cartridge;
