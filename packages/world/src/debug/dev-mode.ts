// 개발 모드. 켜면 화면 좌상단에 FPS를 띄움
// 주소에 ?dev를 붙이면 켜지고 이 브라우저가 기억함(모바일에서 새로 고쳐도 유지). ?dev=0으로 끔
// 설정 메뉴의 "FPS 표시"도 같은 값을 바꿈(setDevMode)
// 카트리지가 WorldOptions.dev로 정하면 주소와 관계없이 그 값을 씀

const storageKey = 'metaverse.dev';

export function isDevMode(option?: boolean): boolean {
    if (option !== undefined) {
        return option;
    }

    const param = new URLSearchParams(location.search).get('dev');

    try {
        if (param !== null) {
            const on = param !== '0' && param !== 'false';
            if (on) {
                localStorage.setItem(storageKey, '1');
            } else {
                localStorage.removeItem(storageKey);
            }
            return on;
        }

        return localStorage.getItem(storageKey) === '1';
    } catch {
        // 사생활 보호 모드 등에서 저장소를 못 쓰면 주소만 봄
        return param !== null && param !== '0' && param !== 'false';
    }
}

export function setDevMode(on: boolean): void {
    try {
        if (on) {
            localStorage.setItem(storageKey, '1');
        } else {
            localStorage.removeItem(storageKey);
        }
    } catch {
        // 저장하지 못해도 이번 입장에는 적용됨
    }
}
