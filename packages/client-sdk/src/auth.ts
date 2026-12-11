// 로그인 API 서버(metaverse-engine/apps/login-api, Go)에 붙는 클라이언트. 게스트, 소셜(구글) 로그인, 계정 연동, 로그아웃, 게임 서버 입장권
// 로그인 토큰은 서버가 HttpOnly 쿠키로 심으므로 이 코드는 토큰을 보지도 저장하지도 않음
// 쿠키가 따라가도록 페이지와 같은 주소의 /auth로 보냄. 개발 서버(Vite)와 운영 프록시가 /auth를 로그인 API 서버로 넘김
//
//   const auth = new AuthClient();
//   const account = await auth.me();                  // 전에 로그인했으면 그 계정, 아니면 null
//   await auth.loginAsGuest();                         // 또는 loginWithGoogle(idToken)
//   await client.loginWithTicket(await auth.ticket('my-game')); // 그 서비스의 게임 서버에 들어감

import { AuthProvider, isSocialProvider } from './engine-protocol.js';

// 공용 계정. 닉네임은 서비스마다 달라 게임 서버가 로그인할 때 알려 줌(LoginResult)
export interface AuthAccount {
    userId: bigint;
    provider: AuthProvider;
}

// 서버가 돌려준 실패 이름
export type AuthErrorCode =
    | 'NotLoggedIn' // 쿠키가 없거나 그 로그인 토큰을 서버가 모름
    | 'InvalidCredential' // 검증에 실패한 소셜 자격 증명
    | 'NotGuest' // 연동하려는 계정이 게스트가 아님
    | 'AccountInUse' // 그 소셜 계정으로 이미 다른 계정이 있음
    | 'GuestLoginDisabled' // 이 서버는 게스트 계정을 받지 않음. 소셜 계정으로 연동하면 들어옴
    | 'UnknownService' // 로그인 API 서버가 입장권을 주지 않는 서비스 이름
    | 'Unavailable' // DB나 그 소셜 로그인 설정이 없거나 잠시 쓸 수 없음
    | 'BadRequest'
    | 'NetworkError'; // 로그인 API 서버에 닿지 못함

export class AuthError extends Error {
    constructor(
        readonly code: AuthErrorCode,
        readonly status: number,
    ) {
        super(`login server: ${code}`);
        this.name = 'AuthError';
    }
}

interface AccountJson {
    userId: string;
    provider: number;
}

function toAccount(json: AccountJson): AuthAccount {
    return { userId: BigInt(json.userId), provider: json.provider as AuthProvider };
}

// 이 서버가 받는 로그인 방식
export interface AuthOptions {
    guest: boolean;
    google: boolean;
}

export class AuthClient {
    // baseUrl: 로그인 API의 경로. 쿠키(Path=/auth)가 따라가도록 페이지와 같은 출처여야 함
    constructor(private readonly baseUrl = '/auth') {}

    // 이 서버가 받는 로그인 방식. 받지 않는 방식의 버튼은 숨기면 됨
    options(): Promise<AuthOptions> {
        return this.request<AuthOptions>('GET', '/options');
    }

    // 이 브라우저가 로그인해 둔 계정. 없으면 null
    async me(): Promise<AuthAccount | null> {
        try {
            return toAccount((await this.request<{ account: AccountJson }>('GET', '/me')).account);
        } catch (error) {
            if (error instanceof AuthError && error.code === 'NotLoggedIn') {
                return null;
            }

            throw error;
        }
    }

    // 새 게스트 계정을 만들어 로그인. 이 브라우저가 쓰던 로그인은 풀림
    async loginAsGuest(): Promise<AuthAccount> {
        return toAccount((await this.request<{ account: AccountJson }>('POST', '/guest')).account);
    }

    // 소셜 로그인으로 받은 자격 증명으로 로그인. 처음 보는 소셜 계정이면 새 계정을 만듦
    async loginWithSocial(provider: AuthProvider, credential: string): Promise<AuthAccount> {
        checkSocial(provider);
        return toAccount((await this.request<{ account: AccountJson }>('POST', '/social', { provider, credential })).account);
    }

    // idToken은 구글 로그인으로 받은 ID 토큰(JWT)
    loginWithGoogle(idToken: string): Promise<AuthAccount> {
        return this.loginWithSocial(AuthProvider.Google, idToken);
    }

    // 로그인한 게스트 계정을 소셜 계정으로 바꿈. 그 뒤로는 그 소셜 로그인으로도 같은 계정에 들어옴
    async link(provider: AuthProvider, credential: string): Promise<AuthAccount> {
        checkSocial(provider);
        return toAccount((await this.request<{ account: AccountJson }>('POST', '/link', { provider, credential })).account);
    }

    linkGoogle(idToken: string): Promise<AuthAccount> {
        return this.link(AuthProvider.Google, idToken);
    }

    // service 게임 서버의 입장권. 받은 뒤 바로 EngineClient.loginWithTicket()으로 넘김
    // service는 게임 서버 설정의 서비스 이름(SERVICE_NAME)과 같아야 함. 다른 서비스의 게임 서버는 받지 않음
    async ticket(service: string): Promise<string> {
        return (await this.request<{ ticket: string }>('POST', '/ticket', { service })).ticket;
    }

    // 이 브라우저의 로그인을 지움. 게스트 계정이면 다시 들어올 수 없게 되므로 먼저 연동을 권함
    async logout(): Promise<void> {
        await this.request('POST', '/logout');
    }

    private async request<T>(method: 'GET' | 'POST', path: string, body: unknown = {}): Promise<T> {
        let response: Response;

        try {
            response = await fetch(`${this.baseUrl}${path}`, {
                method,
                credentials: 'same-origin',
                // POST는 JSON이어야 서버가 받음(다른 사이트의 폼 요청을 막음)
                headers: method === 'POST' ? { 'Content-Type': 'application/json' } : {},
                body: method === 'POST' ? JSON.stringify(body) : undefined,
            });
        } catch {
            throw new AuthError('NetworkError', 0);
        }

        const json = (await response.json().catch(() => ({}))) as { error?: AuthErrorCode };

        if (!response.ok) {
            throw new AuthError(json.error ?? 'Unavailable', response.status);
        }

        return json as T;
    }
}

function checkSocial(provider: AuthProvider): void {
    if (!isSocialProvider(provider)) {
        throw new AuthError('BadRequest', 0);
    }
}
