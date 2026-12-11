import { CreateAudioEngineAsync, CreateSoundAsync, type AudioEngineV2, type StaticSound } from '@babylonjs/core';

import type { WorldSounds } from './options.js';

// 배경음과 발소리. 브라우저는 사용자가 페이지를 누르기 전에는 소리를 내지 못하게 하므로
// 오디오 엔진이 첫 입력에 저절로 풀리고, 그때부터 배경음이 들림. 소리를 받지 못해도 화면은 그대로 돎
export class SoundLayer {
    private engine: AudioEngineV2 | null = null;
    private footsteps: StaticSound[] = [];
    private bgm: StaticSound | null = null;
    private nextFootstep = 0;
    private disposed = false;

    async load(sounds: WorldSounds): Promise<void> {
        try {
            this.engine = await CreateAudioEngineAsync({ resumeOnInteraction: true });

            const footstepVolume = sounds.footstepVolume ?? 0.6;
            this.footsteps = await Promise.all(
                (sounds.footsteps ?? []).map((url, i) => CreateSoundAsync(`footstep-${i}`, url, { volume: footstepVolume })),
            );

            if (sounds.bgm) {
                this.bgm = await CreateSoundAsync('bgm', sounds.bgm, { loop: true, volume: sounds.bgmVolume ?? 0.35 });
            }
        } catch (error) {
            console.warn('Sound is unavailable', error);
            return;
        }

        if (this.disposed) {
            this.dispose();
            return;
        }

        // 잠겨 있으면 풀릴 때(첫 클릭, 키 입력) 시작함
        this.bgm?.play();
    }

    // 걸음 한 번. 발소리를 번갈아 냄
    step(): void {
        if (this.footsteps.length === 0) {
            return;
        }

        this.footsteps[this.nextFootstep].play();
        this.nextFootstep = (this.nextFootstep + 1) % this.footsteps.length;
    }

    dispose(): void {
        this.disposed = true;
        this.bgm?.dispose();
        this.bgm = null;

        for (const sound of this.footsteps) {
            sound.dispose();
        }

        this.footsteps = [];
        this.engine?.dispose();
        this.engine = null;
    }
}
