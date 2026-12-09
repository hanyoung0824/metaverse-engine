import type { Engine } from '@babylonjs/core';

// 숫자를 고치는 간격(ms). 매 프레임 DOM을 고치면 그 자체가 부담이 됨
const refreshMs = 500;

// 화면 좌상단의 FPS 표시. 평균 FPS와, 그동안 가장 느렸던 프레임 시간(끊김이 보이는지)을 함께 보여 줌
export class FpsOverlay {
    private readonly element: HTMLDivElement;
    private frames = 0;
    private worstMs = 0;
    // 첫 프레임에서 정함. 로딩 시간이 첫 측정에 섞이지 않게
    private windowStart = 0;
    private lastFrame = 0;

    constructor(
        private readonly engine: Engine,
        root: HTMLElement,
    ) {
        this.element = document.createElement('div');
        Object.assign(this.element.style, {
            position: 'absolute',
            top: '0.5rem',
            left: '0.5rem',
            zIndex: '10',
            padding: '0.25rem 0.5rem',
            borderRadius: '0.25rem',
            background: 'rgba(0, 0, 0, 0.55)',
            color: '#fff',
            font: '12px/1.4 ui-monospace, SFMono-Regular, Menlo, Consolas, monospace',
            whiteSpace: 'pre',
            pointerEvents: 'none',
            userSelect: 'none',
        } satisfies Partial<CSSStyleDeclaration>);
        root.append(this.element);
    }

    // 렌더 루프에서 매 프레임 부름
    frame(now: number): void {
        if (this.lastFrame === 0) {
            this.windowStart = now;
            this.lastFrame = now;
            return;
        }

        const frameMs = now - this.lastFrame;
        this.lastFrame = now;
        this.frames += 1;
        this.worstMs = Math.max(this.worstMs, frameMs);

        const elapsed = now - this.windowStart;
        if (elapsed < refreshMs) {
            return;
        }

        const fps = (this.frames * 1000) / elapsed;
        const averageMs = elapsed / this.frames;
        const width = this.engine.getRenderWidth();
        const height = this.engine.getRenderHeight();
        this.element.textContent =
            `${fps.toFixed(0)} FPS  ${averageMs.toFixed(1)} ms\n` + `최대 ${this.worstMs.toFixed(1)} ms  ${width}x${height}`;

        this.frames = 0;
        this.worstMs = 0;
        this.windowStart = now;
    }

    dispose(): void {
        this.element.remove();
    }
}
