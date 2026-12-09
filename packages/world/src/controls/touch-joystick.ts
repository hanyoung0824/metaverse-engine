// 터치 화면 왼쪽 아래 가상 조이스틱. 터치 기기에서만 보임(처음 터치하면 나타남)
// 밀어 둔 방향과 세기를 value로 읽음. x는 오른쪽, y는 앞쪽, 길이는 0~1

const baseSize = 120;
const knobSize = 52;
// 손가락이 가운데에서 이만큼 벗어나야 움직임(0~1)
const deadZone = 0.15;

export class TouchJoystick {
    private readonly base: HTMLDivElement;
    private readonly knob: HTMLDivElement;
    private pointerId: number | null = null;
    private x = 0;
    private y = 0;
    private readonly showOnTouch = (event: PointerEvent) => {
        if (event.pointerType === 'touch') {
            this.base.hidden = false;
        }
    };

    constructor(root: HTMLElement) {
        this.base = document.createElement('div');
        Object.assign(this.base.style, {
            position: 'absolute',
            left: 'calc(1.5rem + env(safe-area-inset-left))',
            bottom: 'calc(1.5rem + env(safe-area-inset-bottom))',
            width: `${baseSize}px`,
            height: `${baseSize}px`,
            borderRadius: '50%',
            background: 'rgba(0, 0, 0, 0.18)',
            border: '2px solid rgba(255, 255, 255, 0.35)',
            touchAction: 'none',
            userSelect: 'none',
            webkitUserSelect: 'none',
            zIndex: '10',
        });

        this.knob = document.createElement('div');
        Object.assign(this.knob.style, {
            position: 'absolute',
            left: `${(baseSize - knobSize) / 2 - 2}px`,
            top: `${(baseSize - knobSize) / 2 - 2}px`,
            width: `${knobSize}px`,
            height: `${knobSize}px`,
            borderRadius: '50%',
            background: 'rgba(255, 255, 255, 0.6)',
            pointerEvents: 'none',
        });

        this.base.append(this.knob);
        this.base.hidden = !matchMedia('(pointer: coarse)').matches;
        root.append(this.base);

        this.base.addEventListener('pointerdown', this.onDown);
        this.base.addEventListener('pointermove', this.onMove);
        this.base.addEventListener('pointerup', this.onUp);
        this.base.addEventListener('pointercancel', this.onUp);
        window.addEventListener('pointerdown', this.showOnTouch, true);
    }

    // [오른쪽, 앞쪽]. 놓았으면 [0, 0]
    get value(): [number, number] {
        return [this.x, this.y];
    }

    dispose(): void {
        window.removeEventListener('pointerdown', this.showOnTouch, true);
        this.base.remove();
    }

    private readonly onDown = (event: PointerEvent) => {
        if (this.pointerId !== null) {
            return;
        }

        this.pointerId = event.pointerId;
        this.base.setPointerCapture(event.pointerId);
        this.follow(event);
        event.preventDefault();
    };

    private readonly onMove = (event: PointerEvent) => {
        if (event.pointerId === this.pointerId) {
            this.follow(event);
        }
    };

    private readonly onUp = (event: PointerEvent) => {
        if (event.pointerId !== this.pointerId) {
            return;
        }

        this.pointerId = null;
        this.x = 0;
        this.y = 0;
        this.knob.style.transform = '';
    };

    private follow(event: PointerEvent): void {
        const rect = this.base.getBoundingClientRect();
        const reach = rect.width / 2;
        let dx = (event.clientX - (rect.left + reach)) / reach;
        let dy = (event.clientY - (rect.top + reach)) / reach;
        const length = Math.hypot(dx, dy);

        if (length > 1) {
            dx /= length;
            dy /= length;
        }

        this.knob.style.transform = `translate(${dx * reach}px, ${dy * reach}px)`;
        const strength = Math.min(1, length);

        if (strength < deadZone) {
            this.x = 0;
            this.y = 0;
            return;
        }

        // 데드존 밖부터 0~1로 다시 늘림. 화면 아래쪽이 뒤
        const scale = (strength - deadZone) / (1 - deadZone) / strength;
        this.x = dx * scale;
        this.y = -dy * scale;
    }
}
