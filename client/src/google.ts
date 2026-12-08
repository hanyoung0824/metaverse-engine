// 브라우저에서 구글 로그인 버튼을 띄우고 ID 토큰(JWT)을 받음. Google Identity Services를 씀
// clientId는 서버 설정의 auth.google.clientId와 같은 웹 클라이언트 ID
// 이 페이지의 주소(예: http://localhost:5173)가 구글 콘솔의 "승인된 JavaScript 원본"에 있어야 함
//
//   await renderGoogleButton(element, clientId, (idToken) => client.loginWithGoogle(idToken));

const scriptUrl = 'https://accounts.google.com/gsi/client';

interface GoogleIdentity {
    accounts: {
        id: {
            initialize(config: { client_id: string; callback: (response: { credential: string }) => void }): void;
            renderButton(parent: HTMLElement, options: Record<string, unknown>): void;
        };
    };
}

let loading: Promise<GoogleIdentity> | null = null;
// initialize()는 페이지에서 한 번만 부르고, 받은 토큰은 마지막으로 넘긴 콜백에 넘김
let initializedClientId = '';
let currentHandler: (idToken: string) => void = () => {};

function loadGoogleIdentity(): Promise<GoogleIdentity> {
    loading ??= new Promise((resolve, reject) => {
        const script = document.createElement('script');
        script.src = scriptUrl;
        script.async = true;
        script.onload = () => {
            const google = (window as unknown as { google?: GoogleIdentity }).google;

            if (google?.accounts?.id) {
                resolve(google);
            } else {
                reject(new Error('Google Identity Services did not load'));
            }
        };
        script.onerror = () => {
            loading = null;
            reject(new Error(`could not load ${scriptUrl}`));
        };
        document.head.append(script);
    });

    return loading;
}

export interface GoogleButtonOptions {
    theme?: 'outline' | 'filled_blue' | 'filled_black';
    size?: 'large' | 'medium' | 'small';
    text?: 'signin_with' | 'signup_with' | 'continue_with' | 'signin';
    // 예: 'ko'
    locale?: string;
}

// 버튼을 parent 안에 그림. 사용자가 로그인할 때마다 onIdToken을 부름
// 한 페이지에서 콜백은 하나만 쓰므로 마지막으로 부른 onIdToken이 남음
export async function renderGoogleButton(
    parent: HTMLElement,
    clientId: string,
    onIdToken: (idToken: string) => void,
    options: GoogleButtonOptions = {},
): Promise<void> {
    const google = await loadGoogleIdentity();
    currentHandler = onIdToken;

    if (initializedClientId !== clientId) {
        initializedClientId = clientId;
        google.accounts.id.initialize({ client_id: clientId, callback: (response) => currentHandler(response.credential) });
    }

    google.accounts.id.renderButton(parent, { type: 'standard', theme: 'outline', size: 'large', ...options });
}

export interface GoogleProfile {
    email: string;
    name: string;
}

// 화면에 보여 줄 계정 정보를 ID 토큰에서 꺼냄. 서명은 검사하지 않으므로 표시용으로만 씀(검증은 서버가 함)
export function readGoogleProfile(idToken: string): GoogleProfile {
    try {
        const payload = idToken.split('.')[1] ?? '';
        const base64 = payload.replace(/-/g, '+').replace(/_/g, '/');
        const bytes = Uint8Array.from(atob(base64), (char) => char.charCodeAt(0));
        const claims = JSON.parse(new TextDecoder().decode(bytes)) as { email?: unknown; name?: unknown };

        return {
            email: typeof claims.email === 'string' ? claims.email : '',
            name: typeof claims.name === 'string' ? claims.name : '',
        };
    } catch {
        return { email: '', name: '' };
    }
}
