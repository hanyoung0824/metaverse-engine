// 게임 화면 우상단의 설정 버튼과 메뉴. 프레임 상한과 FPS 표시를 고름
// 고른 값은 이 브라우저에 저장해 다음 입장에도 씀. 저장은 이 파일의 load*/save*가 맡음

export type FrameLimit = '60' | 'unlimited';

const frameLimitKey = 'metaverse.frameLimit';
const showFpsKey = 'metaverse.showFps';

const frameLimitLabels: Record<FrameLimit, string> = {
    '60': '60fps',
    unlimited: '제한 없음',
};

// 저장한 값. 없거나 저장소를 못 쓰면 null
export function loadFrameLimit(): FrameLimit | null {
    try {
        const value = localStorage.getItem(frameLimitKey);
        return value === '60' || value === 'unlimited' ? value : null;
    } catch {
        return null;
    }
}

function saveFrameLimit(limit: FrameLimit): void {
    try {
        localStorage.setItem(frameLimitKey, limit);
    } catch {
        // 저장하지 못해도 이번 입장에는 적용됨
    }
}

// 좌상단 FPS 표시를 켰는지. 기본은 꺼짐
export function loadShowFps(): boolean {
    try {
        return localStorage.getItem(showFpsKey) === '1';
    } catch {
        return false;
    }
}

export function saveShowFps(show: boolean): void {
    try {
        if (show) {
            localStorage.setItem(showFpsKey, '1');
        } else {
            localStorage.removeItem(showFpsKey);
        }
    } catch {
        // 저장하지 못해도 이번 입장에는 적용됨
    }
}

// 초당 그리는 횟수 상한. 0이면 제한 없음(모니터 주사율대로)
export function frameLimitFps(limit: FrameLimit): number {
    return limit === '60' ? 60 : 0;
}

export class SettingsMenu {
    private readonly button: HTMLButtonElement;
    private readonly panel: HTMLDivElement;
    private readonly closeOnOutsideClick = (event: PointerEvent) => {
        if (!this.panel.hidden && !this.panel.contains(event.target as Node) && event.target !== this.button) {
            this.panel.hidden = true;
        }
    };

    constructor(
        root: HTMLElement,
        current: { frameLimit: FrameLimit; showFps: boolean },
        handlers: { onFrameLimitChange: (limit: FrameLimit) => void; onShowFpsChange: (show: boolean) => void },
    ) {
        this.button = document.createElement('button');
        this.button.type = 'button';
        this.button.textContent = '⚙';
        this.button.title = '설정';
        this.button.setAttribute('aria-label', '설정');
        Object.assign(this.button.style, {
            position: 'absolute',
            top: '0.5rem',
            right: '0.5rem',
            zIndex: '10',
            width: '2.25rem',
            height: '2.25rem',
            border: 'none',
            borderRadius: '50%',
            background: 'rgba(0, 0, 0, 0.55)',
            color: '#fff',
            fontSize: '1.1rem',
            cursor: 'pointer',
        } satisfies Partial<CSSStyleDeclaration>);

        this.panel = document.createElement('div');
        this.panel.hidden = true;
        Object.assign(this.panel.style, {
            position: 'absolute',
            top: '3.25rem',
            right: '0.5rem',
            zIndex: '10',
            padding: '0.75rem 1rem',
            borderRadius: '0.5rem',
            background: 'rgba(0, 0, 0, 0.75)',
            color: '#fff',
            font: '14px/1.6 system-ui, sans-serif',
        } satisfies Partial<CSSStyleDeclaration>);

        const title = document.createElement('div');
        title.textContent = '프레임 상한';
        title.style.fontWeight = '600';
        this.panel.append(title);

        for (const limit of Object.keys(frameLimitLabels) as FrameLimit[]) {
            const label = document.createElement('label');
            label.style.display = 'block';
            label.style.cursor = 'pointer';

            const input = document.createElement('input');
            input.type = 'radio';
            input.name = 'metaverse-frame-limit';
            input.value = limit;
            input.checked = limit === current.frameLimit;
            input.addEventListener('change', () => {
                saveFrameLimit(limit);
                handlers.onFrameLimitChange(limit);
                // 포커스가 남아 있으면 방향키가 라디오 버튼을 바꿈
                input.blur();
            });

            label.append(input, ` ${frameLimitLabels[limit]}`);
            this.panel.append(label);
        }

        const fpsLabel = document.createElement('label');
        Object.assign(fpsLabel.style, {
            display: 'block',
            marginTop: '0.5rem',
            paddingTop: '0.5rem',
            borderTop: '1px solid rgba(255, 255, 255, 0.25)',
            cursor: 'pointer',
        } satisfies Partial<CSSStyleDeclaration>);
        const fpsInput = document.createElement('input');
        fpsInput.type = 'checkbox';
        fpsInput.checked = current.showFps;
        fpsInput.addEventListener('change', () => {
            handlers.onShowFpsChange(fpsInput.checked);
            fpsInput.blur();
        });
        fpsLabel.append(fpsInput, ' FPS 표시');
        this.panel.append(fpsLabel);

        this.button.addEventListener('click', () => {
            this.panel.hidden = !this.panel.hidden;
        });
        // 메뉴를 누를 때 카메라 회전이 같이 일어나지 않게
        for (const element of [this.button, this.panel]) {
            element.addEventListener('pointerdown', (event) => event.stopPropagation());
        }
        document.addEventListener('pointerdown', this.closeOnOutsideClick);

        root.append(this.button, this.panel);
    }

    dispose(): void {
        document.removeEventListener('pointerdown', this.closeOnOutsideClick);
        this.button.remove();
        this.panel.remove();
    }
}
