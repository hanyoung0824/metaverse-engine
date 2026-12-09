import { Ray, Vector3, type AbstractMesh, type ArcRotateCamera, type Scene } from '@babylonjs/core';
import { Motion, type Pose, type WorldClient } from '@metaverse/client';

import type { Avatar } from './avatar.js';

// 움직이는 동안 자세를 보내는 간격(ms). 서버 스냅숏 주기(기본 50ms, 20Hz)와 맞춤
const sendIntervalMs = 50;
// 몸의 충돌 반지름과 키의 절반(m). 벽을 지날 때 씀
const bodyRadius = 0.35;
const bodyHalfHeight = 0.9;
// 이보다 높은 턱은 올라가지 못함(m)
const stepHeight = 0.4;
// 바닥이 없을 때 떨어지는 속도(m/s)
const fallSpeed = 9;
// 걸음 사이 시간(초)
const walkStepSeconds = 0.5;
const runStepSeconds = 0.32;

const keyDirections: Record<string, [number, number]> = {
    KeyW: [0, 1],
    ArrowUp: [0, 1],
    KeyS: [0, -1],
    ArrowDown: [0, -1],
    KeyA: [-1, 0],
    ArrowLeft: [-1, 0],
    KeyD: [1, 0],
    ArrowRight: [1, 0],
};

export interface LocalPlayerOptions {
    walkSpeed: number;
    runSpeed: number;
    // 걸음마다 불림(발소리)
    onStep?: () => void;
}

// 내 아바타. 키보드(WASD, 방향키, Shift는 달리기)로 카메라가 보는 쪽 기준으로 움직이고 서버에 자세를 보냄
// 서버가 거부하면 서버 자세로 돌아감. 충돌은 Babylon 충돌(이름이 collider로 시작하는 메시와 checkCollisions를 켠 메시)
export class LocalPlayer {
    private readonly pressed = new Set<string>();
    private running = false;
    // 충돌 검사용 보이지 않는 몸
    private readonly body: AbstractMesh;
    private lastSentAt = -Infinity;
    private lastSent: Pose | null = null;
    private stepTimer = 0;
    private readonly onKeyDown = (event: KeyboardEvent) => this.handleKey(event, true);
    private readonly onKeyUp = (event: KeyboardEvent) => this.handleKey(event, false);
    private readonly onBlur = () => this.pressed.clear();

    constructor(
        private readonly scene: Scene,
        readonly avatar: Avatar,
        private readonly camera: ArcRotateCamera,
        private readonly world: WorldClient,
        private readonly options: LocalPlayerOptions,
        body: AbstractMesh,
    ) {
        this.body = body;
        this.body.ellipsoid = new Vector3(bodyRadius, bodyHalfHeight, bodyRadius);
        this.body.isVisible = false;
        this.body.isPickable = false;
        this.body.checkCollisions = false;

        window.addEventListener('keydown', this.onKeyDown);
        window.addEventListener('keyup', this.onKeyUp);
        window.addEventListener('blur', this.onBlur);
    }

    // 서버가 정한 자세로 옮김(입장, 재접속, 거부)
    teleport(pose: Pose): void {
        this.avatar.setPose({ ...pose, motion: Motion.Idle });
        this.body.position.set(pose.position.x, pose.position.y + bodyHalfHeight, pose.position.z);
        this.lastSent = { ...pose, motion: Motion.Idle };
    }

    update(deltaSeconds: number, nowMs: number): void {
        const [right, forward] = this.inputDirection();
        const moving = right !== 0 || forward !== 0;
        const motion = moving ? (this.running ? Motion.Run : Motion.Walk) : Motion.Idle;

        if (moving) {
            // 카메라가 보는 방향을 바닥에 눕힘. 카메라 → 목표가 앞쪽
            const ahead = this.camera.target.subtract(this.camera.position);
            ahead.y = 0;
            ahead.normalize();
            // 오른손 좌표계라 앞 × 위가 화면 오른쪽
            const side = Vector3.Cross(ahead, Vector3.Up()).normalize();
            const direction = ahead.scale(forward).add(side.scale(right)).normalize();
            const speed = this.running ? this.options.runSpeed : this.options.walkSpeed;

            this.body.moveWithCollisions(direction.scale(speed * deltaSeconds));
            this.avatar.root.rotation.y = Math.atan2(direction.x, direction.z);
        }

        this.followGround(deltaSeconds);
        this.avatar.position.set(this.body.position.x, this.body.position.y - bodyHalfHeight, this.body.position.z);
        this.avatar.setMotion(motion);
        this.playSteps(motion, deltaSeconds);
        this.send(nowMs);
    }

    dispose(): void {
        window.removeEventListener('keydown', this.onKeyDown);
        window.removeEventListener('keyup', this.onKeyUp);
        window.removeEventListener('blur', this.onBlur);
        this.body.dispose();
    }

    private handleKey(event: KeyboardEvent, down: boolean): void {
        // 입력란에 쓰는 중이면 움직이지 않음
        if (event.target instanceof HTMLInputElement || event.target instanceof HTMLTextAreaElement) {
            return;
        }

        this.running = event.shiftKey;

        if (event.code in keyDirections) {
            if (down) {
                this.pressed.add(event.code);
            } else {
                this.pressed.delete(event.code);
            }

            event.preventDefault();
        }
    }

    private inputDirection(): [number, number] {
        let right = 0;
        let forward = 0;

        for (const code of this.pressed) {
            right += keyDirections[code][0];
            forward += keyDirections[code][1];
        }

        return [Math.sign(right), Math.sign(forward)];
    }

    // 발밑으로 광선을 쏴 바닥에 붙임. 턱보다 높으면 올라가지 않고, 바닥이 없으면 떨어짐
    private followGround(deltaSeconds: number): void {
        const feet = this.body.position.y - bodyHalfHeight;
        const origin = new Vector3(this.body.position.x, feet + stepHeight, this.body.position.z);
        const hit = this.scene.pickWithRay(new Ray(origin, Vector3.Down(), stepHeight + 50), (mesh) => mesh.isPickable);

        if (hit?.hit && hit.pickedPoint) {
            const ground = hit.pickedPoint.y;
            const fall = fallSpeed * deltaSeconds;
            this.body.position.y = (ground < feet - fall ? feet - fall : ground) + bodyHalfHeight;
        }
    }

    private playSteps(motion: Motion, deltaSeconds: number): void {
        if (motion === Motion.Idle) {
            this.stepTimer = 0;
            return;
        }

        this.stepTimer -= deltaSeconds;

        if (this.stepTimer <= 0) {
            this.options.onStep?.();
            this.stepTimer = motion === Motion.Run ? runStepSeconds : walkStepSeconds;
        }
    }

    // 움직이는 동안은 간격마다, 동작이 바뀌면 바로 보냄. 멈춰 있으면 보내지 않음
    private send(nowMs: number): void {
        const pose: Pose = {
            position: { x: this.avatar.position.x, y: this.avatar.position.y, z: this.avatar.position.z },
            yaw: this.avatar.yaw,
            motion: this.avatar.getMotion(),
        };
        const last = this.lastSent;
        const motionChanged = !last || last.motion !== pose.motion;
        const changed =
            motionChanged ||
            last.position.x !== pose.position.x ||
            last.position.y !== pose.position.y ||
            last.position.z !== pose.position.z ||
            last.yaw !== pose.yaw;

        if (!changed || (!motionChanged && nowMs - this.lastSentAt < sendIntervalMs)) {
            return;
        }

        this.world.sendMove(pose);
        this.lastSent = pose;
        this.lastSentAt = nowMs;
    }
}
