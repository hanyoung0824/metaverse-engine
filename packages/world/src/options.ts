import type { EngineClient, EnteredUser } from '@metaverse/client';

// 아바타 모델. glTF 2.0 바이너리(.glb), Y-up, 1단위 = 1m, 원점은 두 발 사이 바닥, 앞쪽 +Z, 뼈대 하나
export interface AvatarModel {
    url: string;
    // 애니메이션 클립 이름. run이 없으면 walk를 빠르게 재생함
    clips?: { idle?: string; walk?: string; run?: string };
}

export interface WorldSounds {
    // 걸음마다 번갈아 재생하는 발소리
    footsteps?: string[];
    // 반복 재생하는 배경음
    bgm?: string;
    // 0~1
    footstepVolume?: number;
    bgmVolume?: number;
}

export interface WorldOptions {
    client: EngineClient;
    user: EnteredUser;
    // 그릴 자리. 비어 있는 채로 넘김
    root: HTMLElement;
    // 맵 모델(.glb). 이름이 collider로 시작하는 메시는 충돌에만 쓰고 숨김. 없으면 바닥 판 하나를 깜
    map?: string;
    // 내 아바타와 다른 사람 아바타. 없으면 캡슐을 그림
    avatar?: AvatarModel;
    sounds?: WorldSounds;
    // 초당 이동 거리(m). 서버 WorldSettings.maxSpeed보다 작아야 거부되지 않음
    walkSpeed?: number;
    runSpeed?: number;
    // 저사양 기기용. 1보다 크면 그만큼 낮은 해상도로 그림
    hardwareScaling?: number;
    // 초당 그리는 횟수 상한의 기본값. 없으면 60, 0이면 모니터 주사율대로 그림
    // 사용자가 설정 메뉴에서 60fps나 제한 없음을 고르면 그 값을 씀
    maxFps?: number;
    // 우상단 설정 버튼(프레임 상한 선택). false면 숨김
    settingsMenu?: boolean;
    // 포커스를 잃은 창에서 초당 그리는 횟수. 없으면 15, 0이면 줄이지 않음. 10보다 낮추면 애니메이션이 느려짐
    backgroundFps?: number;
    // 개발 모드(좌상단 FPS 표시). 없으면 주소의 ?dev나 설정 메뉴의 "FPS 표시"를 따름(debug/dev-mode.ts)
    dev?: boolean;
}
