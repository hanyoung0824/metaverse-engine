import {
    ArcRotateCamera,
    Color3,
    Color4,
    DirectionalLight,
    Engine,
    HemisphericLight,
    LoadAssetContainerAsync,
    MeshBuilder,
    Scene,
    StandardMaterial,
    Vector3,
    type AssetContainer,
} from '@babylonjs/core';
import '@babylonjs/loaders/glTF';
import type { Pose, RemotePlayer, WorldSelf } from '@metaverse/client';

import { Avatar } from './avatar.js';
import { CameraRig } from './controls/camera-rig.js';
import { TapToMove } from './controls/tap-to-move.js';
import { TouchJoystick } from './controls/touch-joystick.js';
import { FpsOverlay } from './debug/fps-overlay.js';
import { LocalPlayer } from './local-player.js';
import type { WorldOptions } from './options.js';
import { frameLimitFps, loadFrameLimit, loadShowFps, saveShowFps, SettingsMenu } from './settings-menu.js';
import { SoundLayer } from './sound-layer.js';

// 3D 월드 화면 하나. createWorld()가 만들고, 카트리지는 다시 입장할 때나 나갈 때 dispose()를 부름
// 서버가 월드를 켜지 않았으면(client.world.self가 오지 않으면) 맵만 그리고 아바타는 없음
export class WorldView {
    readonly engine: Engine;
    readonly scene: Scene;
    readonly camera: ArcRotateCamera;
    readonly canvas: HTMLCanvasElement;

    private avatarModel: AssetContainer | null = null;
    private local: LocalPlayer | null = null;
    private readonly remotes = new Map<RemotePlayer, Avatar>();
    // 서버 없이 붙인 아바타(시험, 성능 측정용)
    private readonly extras = new Set<Avatar>();
    private readonly sounds = new SoundLayer();
    private readonly resizeObserver: ResizeObserver;
    private readonly cameraRig: CameraRig;
    private readonly joystick: TouchJoystick;
    private readonly tapToMove: TapToMove;
    private fps: FpsOverlay | null;
    private readonly settingsMenu: SettingsMenu | null;
    // 포커스가 있는 창의 초당 그리는 횟수 상한. 0이면 제한 없음. 설정 메뉴에서 바꿈
    private maxFps: number;
    private disposed = false;

    constructor(private readonly options: WorldOptions) {
        this.canvas = document.createElement('canvas');
        this.canvas.style.width = '100%';
        // 받은 자리를 가득 채움. 엔진 웹 페이지는 입장하면 그 자리를 창 전체로 키움
        this.canvas.style.height = '100%';
        this.canvas.style.display = 'block';
        this.canvas.style.touchAction = 'none';
        options.root.append(this.canvas);

        this.engine = new Engine(this.canvas, true, { stencil: false, preserveDrawingBuffer: false }, true);
        this.engine.setHardwareScalingLevel(options.hardwareScaling ?? 1);

        this.scene = new Scene(this.engine);
        // glTF와 같은 좌표계. 서버 좌표, 맵을 만든 도구의 좌표가 그대로 맞음
        this.scene.useRightHandedSystem = true;
        this.scene.collisionsEnabled = true;
        this.scene.clearColor = new Color4(0.62, 0.75, 0.88, 1);

        const sky = new HemisphericLight('sky', new Vector3(0, 1, 0), this.scene);
        sky.intensity = 0.8;
        sky.groundColor = new Color3(0.35, 0.33, 0.3);
        const sun = new DirectionalLight('sun', new Vector3(-0.4, -1, -0.3), this.scene);
        sun.intensity = 0.7;

        this.camera = new ArcRotateCamera('camera', -Math.PI / 2, 1.15, 6, Vector3.Zero(), this.scene);
        this.camera.lowerBetaLimit = 0.3;
        this.camera.upperBetaLimit = 1.5;
        this.camera.wheelDeltaPercentage = 0.01;
        this.camera.minZ = 0.1;
        // 방향키는 아바타가 씀
        this.camera.inputs.removeByType('ArcRotateCameraKeyboardMoveInput');
        this.camera.attachControl(this.canvas, true);
        // 따라가기, 벽 막힘, 거리 한계, 핀치 줌은 CameraRig가 맡음
        this.cameraRig = new CameraRig(this.scene, this.camera);
        this.cameraRig.snap(Vector3.Zero());

        this.joystick = new TouchJoystick(options.root);
        // 바닥을 누르면 걸어감. 클릭할 때 Shift를 누르고 있으면 달림
        this.tapToMove = new TapToMove(this.scene, (point, event) => this.local?.moveTo(point, event.shiftKey));

        this.resizeObserver = new ResizeObserver(() => this.engine.resize());
        this.resizeObserver.observe(this.canvas);

        this.fps = loadShowFps() ? new FpsOverlay(this.engine, options.root) : null;

        // 사용자가 메뉴에서 고른 값이 있으면 카트리지 기본값보다 앞섬
        const savedLimit = loadFrameLimit();
        this.maxFps = savedLimit ? frameLimitFps(savedLimit) : (options.maxFps ?? 60);
        this.settingsMenu =
            options.settingsMenu === false
                ? null
                : new SettingsMenu(
                      options.root,
                      { frameLimit: this.maxFps > 0 ? '60' : 'unlimited', showFps: this.fps !== null },
                      {
                          onFrameLimitChange: (limit) => {
                              this.maxFps = frameLimitFps(limit);
                          },
                          onShowFpsChange: (show) => this.showFps(show),
                      },
                  );
    }

    // 좌상단 FPS 표시를 켜고 끔. 이 브라우저에 저장해 다음 입장에도 씀
    showFps(show: boolean): void {
        saveShowFps(show);

        if (show && !this.fps) {
            this.fps = new FpsOverlay(this.engine, this.options.root);
        } else if (!show && this.fps) {
            this.fps.dispose();
            this.fps = null;
        }
    }

    // 맵, 아바타 모델, 소리를 받은 뒤 월드 패킷을 따라 아바타를 만들고 그리기 시작함
    async start(): Promise<void> {
        const [map, avatarModel] = await Promise.all([
            this.options.map ? LoadAssetContainerAsync(this.options.map, this.scene) : null,
            this.options.avatar ? LoadAssetContainerAsync(this.options.avatar.url, this.scene) : null,
        ]);

        if (this.disposed) {
            map?.dispose();
            avatarModel?.dispose();
            return;
        }

        if (map) {
            this.addMap(map);
        } else {
            this.addGround();
        }

        this.avatarModel = avatarModel;
        void this.sounds.load(this.options.sounds ?? {});
        this.followWorld();

        const intervalMs = (fps: number) => (fps > 0 ? 1000 / fps : 0);
        const backgroundIntervalMs = intervalMs(this.options.backgroundFps ?? 15);
        let last = performance.now();
        // 다음에 그릴 시각. 모니터 주사율이 상한으로 나누어떨어지지 않아도(144Hz에 120) 평균이 상한에 맞게 쌓아 감
        let nextFrame = 0;
        this.engine.runRenderLoop(() => {
            // 페이지가 게임 화면을 치웠으면(다른 곳에서 로그인해 끊김 등) 멈춤
            if (!this.canvas.isConnected) {
                this.dispose();
                return;
            }

            const now = performance.now();
            // 초당 그리는 횟수 상한. 포커스를 잃은 창(다른 창을 보는 중)은 더 낮춤. 위치 패킷은 이와 관계없이 계속 받음
            const frameIntervalMs = document.hasFocus() ? intervalMs(this.maxFps) : backgroundIntervalMs;
            if (frameIntervalMs > 0) {
                // 1ms는 프레임 시각이 조금씩 흔들려도 건너뛰지 않게 두는 여유
                if (now < nextFrame - 1) {
                    return;
                }
                // 오래 멈췄다 돌아오면 밀린 만큼 몰아 그리지 않게 지금부터 다시 셈
                nextFrame = Math.max(nextFrame + frameIntervalMs, now);
            }
            // 탭이 숨었다 돌아오면 한꺼번에 움직이지 않게 자름
            const delta = Math.min(0.1, (now - last) / 1000);
            last = now;
            this.update(delta, now);
            this.scene.render();
            this.fps?.frame(now);
        });
    }

    // 서버 없이 아바타를 붙임. 시험이나 성능 측정용. 다 쓰면 removeAvatar()
    addAvatar(nickname: string, pose: Pose): Avatar {
        const avatar = this.createAvatar(nickname);
        avatar.setPose(pose);
        this.extras.add(avatar);
        return avatar;
    }

    removeAvatar(avatar: Avatar): void {
        if (this.extras.delete(avatar)) {
            avatar.dispose();
        }
    }

    dispose(): void {
        if (this.disposed) {
            return;
        }

        this.disposed = true;
        const world = this.options.client.world;
        world.onEntered = undefined;
        world.onPlayerJoined = undefined;
        world.onPlayerLeft = undefined;
        world.onMoveRejected = undefined;

        this.resizeObserver.disconnect();
        this.fps?.dispose();
        this.settingsMenu?.dispose();
        this.tapToMove.dispose();
        this.joystick.dispose();
        this.sounds.dispose();
        this.local?.dispose();
        this.engine.stopRenderLoop();
        this.scene.dispose();
        this.engine.dispose();
        this.canvas.remove();
    }

    private addMap(map: AssetContainer): void {
        map.addAllToScene();

        for (const mesh of map.meshes) {
            if (mesh.name.toLowerCase().startsWith('collider')) {
                // 충돌 전용. 보이지 않고 바닥 광선에도 걸리지 않음
                mesh.isVisible = false;
                mesh.isPickable = false;
                mesh.checkCollisions = true;
            } else {
                mesh.isPickable = true;
            }
        }

        // 충돌 메시가 없으면 보이는 메시로 막음
        if (!map.meshes.some((mesh) => mesh.checkCollisions)) {
            for (const mesh of map.meshes) {
                mesh.checkCollisions = true;
            }
        }
    }

    // 맵이 없을 때 쓰는 100m 바닥
    private addGround(): void {
        const ground = MeshBuilder.CreateGround('ground', { width: 100, height: 100 }, this.scene);
        const material = new StandardMaterial('ground', this.scene);
        material.diffuseColor = new Color3(0.45, 0.55, 0.4);
        ground.material = material;
        ground.isPickable = true;
    }

    private createAvatar(nickname: string): Avatar {
        const model = this.avatarModel && this.options.avatar ? { container: this.avatarModel, options: this.options.avatar } : null;
        return new Avatar(this.scene, nickname, model);
    }

    // 월드 상태를 따라감. 이미 받아 둔 상태(입장 직후 온 패킷)부터 그림
    private followWorld(): void {
        const world = this.options.client.world;

        world.onEntered = (self) => this.enterLocal(self);
        world.onPlayerJoined = (player) => this.remotes.set(player, this.createAvatar(player.nickname));
        world.onPlayerLeft = (player) => {
            this.remotes.get(player)?.dispose();
            this.remotes.delete(player);
        };
        world.onMoveRejected = (pose) => this.local?.teleport(pose);

        if (world.self) {
            this.enterLocal(world.self);
        }

        for (const player of world.players.values()) {
            this.remotes.set(player, this.createAvatar(player.nickname));
        }
    }

    private enterLocal(self: WorldSelf): void {
        if (!this.local) {
            const body = MeshBuilder.CreateCapsule('local-body', { height: 1.8, radius: 0.35 }, this.scene);
            this.local = new LocalPlayer(
                this.scene,
                this.createAvatar(this.options.user.nickname),
                this.camera,
                this.options.client.world,
                {
                    walkSpeed: this.options.walkSpeed ?? 2,
                    runSpeed: this.options.runSpeed ?? 5,
                    onStep: () => this.sounds.step(),
                    stick: () => this.joystick.value,
                },
                body,
            );
        }

        this.local.teleport(self.pose);
        this.cameraRig.snap(this.local.avatar.position);
        // 처음에는 아바타 뒤에서 봄
        this.camera.alpha = -self.pose.yaw - Math.PI / 2;
    }

    private update(deltaSeconds: number, nowMs: number): void {
        const world = this.options.client.world;

        if (this.local) {
            this.local.update(deltaSeconds, nowMs);
            this.local.avatar.update(deltaSeconds);
            this.cameraRig.update(this.local.avatar.position, deltaSeconds);
        }

        for (const [player, avatar] of this.remotes) {
            avatar.setPose(world.samplePose(player));
            avatar.update(deltaSeconds);
        }

        for (const avatar of this.extras) {
            avatar.update(deltaSeconds);
        }
    }
}
