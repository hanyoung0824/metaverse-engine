import { PointerEventTypes, Vector3, type Observer, type PointerInfo, type Scene } from '@babylonjs/core';

// 이보다 가파른 면(벽)을 누르면 가지 않음. 면이 위를 향하는 정도(법선 y)
const minFloorNormalY = 0.5;

// 바닥을 누르거나 클릭하면 그 자리를 알려 줌. 드래그(카메라 회전)는 Babylon이 탭으로 치지 않음
export class TapToMove {
    private readonly observer: Observer<PointerInfo>;

    constructor(
        private readonly scene: Scene,
        onTap: (point: Vector3, event: PointerEvent) => void,
    ) {
        this.observer = scene.onPointerObservable.add((info) => {
            const event = info.event as PointerEvent;
            // 마우스는 왼쪽 버튼만
            if (event.pointerType === 'mouse' && event.button !== 0) {
                return;
            }

            const point = this.pickFloor();
            if (point) {
                onTap(point, event);
            }
        }, PointerEventTypes.POINTERTAP);
    }

    dispose(): void {
        this.scene.onPointerObservable.remove(this.observer);
    }

    // 바닥 광선과 같은 메시(보이고 누를 수 있는 맵 메시)만 봄. 아바타, 충돌 전용 메시는 빠짐
    private pickFloor(): Vector3 | null {
        const hit = this.scene.pick(
            this.scene.pointerX,
            this.scene.pointerY,
            (mesh) => mesh.isPickable && mesh.isVisible && mesh.isEnabled(),
        );

        if (!hit?.hit || !hit.pickedPoint) {
            return null;
        }

        const normal = hit.getNormal(true);
        if (normal && normal.y < minFloorNormalY) {
            return null;
        }

        return hit.pickedPoint.clone();
    }
}
