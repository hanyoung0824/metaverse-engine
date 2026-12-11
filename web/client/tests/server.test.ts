// 실제 서버에 붙는 테스트. METAVERSE_TEST_SERVER_URL(게임 서버)과 METAVERSE_TEST_LOGIN_URL(로그인 API 서버)이 있을 때만 돌림
// 게임 서버는 서비스 DB와 입장권 키를 켜고 콘텐츠 프로토콜 버전 1인 카트리지로 띄움. 예: my-game
// 서비스 이름은 METAVERSE_TEST_SERVICE(없으면 test-game). 로그인 API 서버의 services와 게임 서버의 SERVICE_NAME에 넣음
//   METAVERSE_TEST_SERVER_URL=ws://127.0.0.1:12345 METAVERSE_TEST_LOGIN_URL=http://127.0.0.1:8080 npm test
import { describe, expect, it } from 'vitest';

import { AuthProvider, EngineClient, LoginResult, SetNicknameResult } from '../src/index.js';

const url = process.env.METAVERSE_TEST_SERVER_URL;
const loginUrl = process.env.METAVERSE_TEST_LOGIN_URL;
const contentProtocolVersion = Number(process.env.METAVERSE_TEST_CONTENT_VERSION ?? 1);
const service = process.env.METAVERSE_TEST_SERVICE ?? 'test-game';

function makeClient(): EngineClient {
    return new EngineClient({ url: url!, contentProtocolVersion, reconnectMaxDelaySeconds: 0 });
}

// Node의 fetch는 쿠키를 들고 다니지 않으므로 브라우저 대신 쿠키를 넘김
async function post(
    path: string,
    cookie = '',
    body: unknown = path === '/ticket' ? { service } : {},
): Promise<{ status: number; body: Record<string, unknown>; cookie: string }> {
    const response = await fetch(`${loginUrl}/auth${path}`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json', ...(cookie ? { Cookie: cookie } : {}) },
        body: JSON.stringify(body),
    });
    const setCookie = response.headers.get('set-cookie') ?? '';
    return { status: response.status, body: (await response.json()) as Record<string, unknown>, cookie: setCookie.split(';')[0] ?? '' };
}

async function newGuestTicket(): Promise<{ cookie: string; ticket: string }> {
    const guest = await post('/guest');
    const ticket = await post('/ticket', guest.cookie);
    return { cookie: guest.cookie, ticket: ticket.body.ticket as string };
}

describe.skipIf(!url || !loginUrl)('engine server', () => {
    it('logs in with a ticket, sets a nickname and comes back with a new ticket', async () => {
        const { cookie, ticket } = await newGuestTicket();
        const first = makeClient();
        await first.connect();

        const login = await first.loginWithTicket(ticket);
        expect(login.result).toBe(LoginResult.Ok);
        expect(login.userId).toBeGreaterThan(0n);
        expect(login.provider).toBe(AuthProvider.Guest);
        expect(login.nickname).toBe('');

        const entered = new Promise((resolve) => (first.onEntered = resolve));
        const nickname = `ts${Date.now() % 1e9}`;
        expect(await first.setNickname(nickname)).toEqual({ result: SetNicknameResult.Ok, nickname });
        expect(await entered).toEqual({ userId: login.userId, provider: AuthProvider.Guest, nickname });

        // 입장권은 한 번만. 같은 계정은 동시에 두 번 들어오지 못함
        const second = makeClient();
        await second.connect();
        expect((await second.loginWithTicket(ticket)).result).toBe(LoginResult.InvalidTicket);
        const another = (await post('/ticket', cookie)).body.ticket as string;
        expect((await second.loginWithTicket(another)).result).toBe(LoginResult.AccountInUse);

        // 로그아웃한 뒤에는 새 입장권으로 같은 계정에 들어옴
        first.close();
        await new Promise((resolve) => setTimeout(resolve, 300));
        const again = await second.loginWithTicket((await post('/ticket', cookie)).body.ticket as string);
        expect(again).toEqual({ result: LoginResult.Ok, userId: login.userId, provider: AuthProvider.Guest, nickname });
        expect(second.isEntered).toBe(true);
        second.close();
    });

    it('rejects an unknown ticket and a nickname that breaks the rules', async () => {
        const client = makeClient();
        await client.connect();
        expect((await client.loginWithTicket('unknown')).result).toBe(LoginResult.InvalidTicket);
        expect((await client.setNickname(' bad')).result).toBe(SetNicknameResult.InvalidNickname);
        client.close();
    });

    it('gives tickets only for services the login server knows', async () => {
        const guest = await post('/guest');
        const refused = await post('/ticket', guest.cookie, { service: 'no-such-service' });
        expect(refused.status).toBe(400);
        expect(refused.body.error).toBe('UnknownService');
    });
});
