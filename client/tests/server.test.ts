// 실제 서버에 붙는 테스트. METAVERSE_TEST_SERVER_URL이 있을 때만 돌림
// 서버는 DB가 켜진 카트리지로 띄움. 예: hello-cartridge (콘텐츠 프로토콜 버전 1)
//   METAVERSE_TEST_SERVER_URL=ws://127.0.0.1:12345 npm test
import { describe, expect, it } from 'vitest';

import { AuthProvider, EngineClient, LinkAccountResult, LoginResult, SetNicknameResult } from '../src/index.js';

const url = process.env.METAVERSE_TEST_SERVER_URL;
const contentProtocolVersion = Number(process.env.METAVERSE_TEST_CONTENT_VERSION ?? 1);

function makeClient(): EngineClient {
    return new EngineClient({ url: url!, contentProtocolVersion, reconnectMaxDelaySeconds: 0 });
}

describe.skipIf(!url)('engine server', () => {
    it('logs in as a new guest, sets a nickname and logs in again with the token', async () => {
        const first = makeClient();
        await first.connect();

        const login = await first.loginAsGuest();
        expect(login.result).toBe(LoginResult.Ok);
        expect(login.userId).toBeGreaterThan(0n);
        expect(login.provider).toBe(AuthProvider.Guest);
        expect(login.nickname).toBe('');
        expect(login.loginToken).not.toBe('');

        const entered = new Promise((resolve) => (first.onEntered = resolve));
        const nickname = `ts${Date.now() % 1e9}`;
        const set = await first.setNickname(nickname);
        expect(set).toEqual({ result: SetNicknameResult.Ok, nickname });
        expect(await entered).toEqual({ userId: login.userId, provider: AuthProvider.Guest, nickname });
        expect(await first.setNickname('again')).toEqual({ result: SetNicknameResult.AlreadySet, nickname: '' });

        // 같은 계정은 동시에 두 번 들어오지 못함
        const second = makeClient();
        await second.connect();
        expect((await second.loginWithToken(login.loginToken)).result).toBe(LoginResult.AccountInUse);

        // 로그아웃한 뒤에는 같은 토큰으로 같은 계정에 들어옴
        first.close();
        await new Promise((resolve) => setTimeout(resolve, 300));
        const again = await second.loginWithToken(login.loginToken);
        expect(again).toEqual({
            result: LoginResult.Ok,
            userId: login.userId,
            provider: AuthProvider.Guest,
            nickname,
            loginToken: '',
        });
        expect(second.isEntered).toBe(true);
        second.close();
    });

    it('rejects an unknown login token and a fake Google token', async () => {
        const client = makeClient();
        await client.connect();
        expect((await client.loginWithToken('unknown')).result).toBe(LoginResult.InvalidToken);

        const google = (await client.loginWithGoogle('not.a.jwt')).result;
        expect([LoginResult.InvalidToken, LoginResult.Unavailable]).toContain(google);

        expect((await client.loginAsGuest()).result).toBe(LoginResult.Ok);
        const link = await client.linkGoogle('not.a.jwt');
        expect([LinkAccountResult.InvalidToken, LinkAccountResult.Unavailable]).toContain(link);
        client.close();
    });

    it('does not send a nickname that breaks the rules', async () => {
        const client = makeClient();
        await client.connect();
        expect((await client.setNickname(' bad')).result).toBe(SetNicknameResult.InvalidNickname);
        client.close();
    });
});
