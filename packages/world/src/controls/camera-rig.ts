import { Ray, Vector3, type ArcRotateCamera, type ArcRotateCameraPointersInput, type Scene } from '@babylonjs/core';

// 카메라가 보는 높이(m). 아바타 가슴께
const targetHeight = 1.4;
// 사용자가 고를 수 있는 거리(m). 휠, 핀치로 바꿈
const minDistance = 2;
const maxDistance = 14;
// 벽에 막혔을 때 가장 가까이 오는 거리(m)와 벽에서 띄우는 거리(m)
const closestDistance = 0.4;
const wallGap = 0.2;
// 따라가는 빠르기(1/s). 클수록 바짝 붙음. 뛸 때(5m/s) 약 0.4m 늦게 따라옴
const followRate = 12;
// 벽에서 벗어나 원래 거리로 돌아가는 빠르기(1/s). 막힐 때는 바로 당겨짐
const releaseRate = 6;

// 3인칭 카메라. 아바타를 부드럽게 따라가고, 벽에 막히면 앞으로 당겨 벽을 뚫지 않게 함
// 회전과 줌은 Babylon 입력(마우스 드래그, 휠, 한 손가락 드래그, 두 손가락 핀치)을 그대로 씀
export class CameraRig {
    // 사용자가 고른 거리. 벽 때문에 당겨진 거리(camera.radius)와 따로 둠
    private desiredDistance: number;
    // 지난 프레임에 카메라에 넣은 거리. 이와 달라졌으면 사용자가 줌한 것
    private appliedDistance: number;
    private readonly goal = new Vector3();

    constructor(
        private readonly scene: Scene,
        private readonly camera: ArcRotateCamera,
    ) {
        this.desiredDistance = camera.radius;
        this.appliedDistance = camera.radius;
        // 거리 한계는 여기서 맞춤. 카메라 한계를 그대로 두면 벽에 막혀도 가까이 오지 못함
        camera.lowerRadiusLimit = closestDistance;
        camera.upperRadiusLimit = maxDistance;

        const pointers = camera.inputs.attached.pointers as ArcRotateCameraPointersInput | undefined;
        if (pointers) {
            // 두 손가락은 줌만. 손가락 사이가 벌어진 만큼 가까워짐
            pointers.pinchZoom = true;
            pointers.useNaturalPinchZoom = true;
            pointers.multiTouchPanning = false;
            pointers.multiTouchPanAndZoom = false;
            // 오른쪽 드래그, Ctrl 드래그로 목표를 옮기지 않음. 목표는 늘 아바타
            pointers.panningSensibility = 0;
        }
    }

    // 아바타 발 위치로 바로 옮김(입장, 순간 이동)
    snap(feet: Vector3): void {
        this.camera.target.set(feet.x, feet.y + targetHeight, feet.z);
    }

    // 매 프레임 그리기 전에 부름
    update(feet: Vector3, deltaSeconds: number): void {
        // 지난 프레임 뒤에 휠이나 핀치로 바뀐 만큼 사용자 거리에 더함
        this.desiredDistance += this.camera.radius - this.appliedDistance;
        this.desiredDistance = Math.min(maxDistance, Math.max(minDistance, this.desiredDistance));

        this.goal.set(feet.x, feet.y + targetHeight, feet.z);
        const target = this.camera.target;
        const follow = 1 - Math.exp(-followRate * deltaSeconds);
        target.addInPlace(this.goal.subtract(target).scaleInPlace(follow));

        const allowed = this.distanceToWall(target);
        let distance = Math.min(this.desiredDistance, allowed);
        // 막혔으면 바로 당기고, 풀렸으면 천천히 뒤로 감
        if (distance > this.appliedDistance) {
            distance = this.appliedDistance + (distance - this.appliedDistance) * (1 - Math.exp(-releaseRate * deltaSeconds));
        }

        this.camera.radius = distance;
        this.appliedDistance = distance;
    }

    // 목표에서 카메라 쪽으로 광선을 쏴 충돌 메시까지 거리. 없으면 사용자 거리
    private distanceToWall(target: Vector3): number {
        const { alpha, beta } = this.camera;
        // ArcRotateCamera가 위치를 정하는 식과 같은 방향
        const back = new Vector3(Math.cos(alpha) * Math.sin(beta), Math.cos(beta), Math.sin(alpha) * Math.sin(beta));
        const hit = this.scene.pickWithRay(
            new Ray(target, back, this.desiredDistance + wallGap),
            (mesh) => mesh.checkCollisions && mesh.isEnabled(),
        );

        if (!hit?.hit) {
            return this.desiredDistance;
        }

        return Math.max(closestDistance, hit.distance - wallGap);
    }
}
