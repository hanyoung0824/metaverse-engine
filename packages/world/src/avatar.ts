import {
    Color3,
    DynamicTexture,
    MeshBuilder,
    StandardMaterial,
    TransformNode,
    type AnimationGroup,
    type AssetContainer,
    type Scene,
} from '@babylonjs/core';
import { Motion, type Pose } from '@metaverse/client';

import type { AvatarModel } from './options.js';

// 동작이 바뀔 때 애니메이션을 섞는 시간(초)
const blendSeconds = 0.2;
// 이름표 높이(m). 모델 키와 관계없이 머리 위쯤
const labelHeight = 2.4;

interface Clip {
    group: AnimationGroup;
    speedRatio: number;
}

// 아바타 하나. 모델(없으면 캡슐), 이름표, 동작에 맞춘 애니메이션
// 자세는 setPose()로 정하고, update()를 매 프레임 불러 애니메이션을 섞음
export class Avatar {
    readonly root: TransformNode;
    private readonly clips = new Map<Motion, Clip>();
    private motion = Motion.Idle;
    // 이 아바타만 쓰는 재질(이름표, 캡슐). 모델 재질은 다른 아바타와 같이 쓰므로 여기 넣지 않음
    private readonly ownMaterials: StandardMaterial[] = [];

    constructor(scene: Scene, nickname: string, model: { container: AssetContainer; options: AvatarModel } | null) {
        this.root = new TransformNode(`avatar:${nickname}`, scene);

        if (model) {
            this.attachModel(model.container, model.options);
        } else {
            this.attachCapsule(scene);
        }

        this.attachLabel(scene, nickname);

        // 바닥을 찾는 광선에 아바타가 걸리지 않게
        for (const mesh of this.root.getChildMeshes()) {
            mesh.isPickable = false;
        }
    }

    get position() {
        return this.root.position;
    }

    get yaw(): number {
        return this.root.rotation.y;
    }

    setPose(pose: Pose): void {
        this.root.position.set(pose.position.x, pose.position.y, pose.position.z);
        this.root.rotation.y = pose.yaw;
        this.setMotion(pose.motion);
    }

    setMotion(motion: Motion): void {
        this.motion = motion;
    }

    getMotion(): Motion {
        return this.motion;
    }

    // 지금 동작의 클립은 1로, 나머지는 0으로 조금씩 옮김
    update(deltaSeconds: number): void {
        const step = Math.min(1, deltaSeconds / blendSeconds);
        const active = this.clips.get(this.motion) ?? this.clips.get(Motion.Idle);

        // Run 클립이 없으면 Walk와 같은 그룹이라 그룹 단위로 섞음
        for (const group of new Set([...this.clips.values()].map((clip) => clip.group))) {
            const target = group === active?.group ? 1 : 0;
            group.weight += (target - group.weight) * step;
        }

        if (active) {
            active.group.speedRatio = active.speedRatio;
        }
    }

    dispose(): void {
        for (const clip of this.clips.values()) {
            clip.group.dispose();
        }

        // 모델 재질과 텍스처는 다른 아바타도 쓰므로 노드만 지움. 같이 지우면 남은 아바타가 하얗게 나옴
        this.root.dispose(false, false);

        for (const material of this.ownMaterials) {
            material.dispose(true, true);
        }
    }

    private attachModel(container: AssetContainer, options: AvatarModel): void {
        // 같은 모델을 여러 명이 쓰므로 복제함. 재질은 같이 씀
        const entries = container.instantiateModelsToScene((name) => name, false);

        for (const node of entries.rootNodes) {
            node.parent = this.root;
        }

        const names = { idle: 'Idle', walk: 'Walk', run: 'Run', ...options.clips };
        const find = (name: string) => entries.animationGroups.find((group) => group.name === name);
        const idle = find(names.idle);
        const walk = find(names.walk);
        const run = find(names.run);

        // 모든 클립을 반복 재생해 두고 weight로 섞음
        for (const group of entries.animationGroups) {
            group.stop();
        }

        const add = (motion: Motion, group: AnimationGroup | undefined, speedRatio = 1) => {
            if (!group) {
                return;
            }

            if (!group.isPlaying) {
                group.start(true);
                group.weight = 0;
            }

            this.clips.set(motion, { group, speedRatio });
        };

        add(Motion.Idle, idle);
        add(Motion.Walk, walk);
        // Run 클립이 없으면 Walk를 빨리 돌림
        add(Motion.Run, run ?? walk, run ? 1 : 1.8);

        if (idle) {
            idle.weight = 1;
        }
    }

    private attachCapsule(scene: Scene): void {
        const body = MeshBuilder.CreateCapsule('body', { height: 1.8, radius: 0.35 }, scene);
        body.position.y = 0.9;
        body.parent = this.root;

        // 앞쪽을 알 수 있게 코를 붙임
        const nose = MeshBuilder.CreateBox('nose', { size: 0.2 }, scene);
        nose.position.set(0, 1.5, 0.35);
        nose.parent = this.root;

        const material = new StandardMaterial('capsule', scene);
        material.diffuseColor = Color3.FromHSV(Math.random() * 360, 0.5, 0.9);
        body.material = material;
        nose.material = material;
        this.ownMaterials.push(material);
    }

    private attachLabel(scene: Scene, nickname: string): void {
        const width = 512;
        const height = 96;
        const texture = new DynamicTexture('label', { width, height }, scene, true);
        texture.hasAlpha = true;
        // 브라우저에서는 2D 캔버스 컨텍스트
        const context = texture.getContext() as unknown as CanvasRenderingContext2D;
        context.clearRect(0, 0, width, height);
        context.font = 'bold 56px sans-serif';
        context.textAlign = 'center';
        context.textBaseline = 'middle';
        context.lineWidth = 8;
        context.strokeStyle = 'rgba(0, 0, 0, 0.7)';
        context.strokeText(nickname, width / 2, height / 2);
        context.fillStyle = '#ffffff';
        context.fillText(nickname, width / 2, height / 2);
        texture.update();

        const material = new StandardMaterial('label', scene);
        material.diffuseTexture = texture;
        material.emissiveColor = Color3.White();
        material.disableLighting = true;
        material.useAlphaFromDiffuseTexture = true;
        material.backFaceCulling = false;
        this.ownMaterials.push(material);

        const plane = MeshBuilder.CreatePlane('label', { width: 1.6, height: 0.3 }, scene);
        plane.material = material;
        plane.position.y = labelHeight;
        plane.billboardMode = TransformNode.BILLBOARDMODE_ALL;
        plane.isPickable = false;
        plane.parent = this.root;
    }
}
