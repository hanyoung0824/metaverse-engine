// 로그인 API를 실제 계정 DB로 확인함. METAVERSE_TEST_DATABASE_URL이 없으면 건너뜀
// 구글 검증은 가짜로 바꿔 끼움: "google:<sub>"는 그 sub로 통과, 그 밖에는 틀린 토큰
import pg from 'pg';
import { afterAll, beforeAll, describe, expect, it } from 'vitest';

import { AuthProvider, hashToken, inTransaction } from '../src/accounts.ts';
import { buildLoginApp, cookieName } from '../src/app.ts';

const databaseUrl = process.env.METAVERSE_TEST_DATABASE_URL;
const suffix = `${Date.now()}-${Math.floor(Math.random() * 1e6)}`;

describe.skipIf(!databaseUrl)('login server', () => {
    const pool = new pg.Pool({ connectionString: databaseUrl });
    const app = buildLoginApp({
        pool,
        verifiers: {
            [AuthProvider.Google]: async (credential) =>
                credential.startsWith('google:')
                    ? { status: 'Valid', subject: `login-test-${credential.slice(7)}-${suffix}` }
                    : { status: 'Invalid', reason: 'test' },
        },
        secureCookie: false,
        ticketLifetimeSeconds: 60,
        cookieLifetimeSeconds: 3600,
    });

    beforeAll(() => app.ready());
    afterAll(async () => {
        await app.close();
        await pool.end();
    });

    // 브라우저처럼 쿠키 하나를 들고 다님
    function browser() {
        let token = '';

        const send = async (method: 'GET' | 'POST', url: string, body?: unknown, contentType = 'application/json') => {
            const response = await app.inject({
                method,
                url,
                headers: {
                    ...(method === 'POST' ? { 'content-type': contentType } : {}),
                    ...(token ? { cookie: `other=1; ${cookieName}=${token}` } : {}),
                },
                payload: method === 'POST' ? JSON.stringify(body ?? {}) : undefined,
            });
            const setCookie = String(response.headers['set-cookie'] ?? '');

            if (setCookie.startsWith(`${cookieName}=`)) {
                token = setCookie.slice(cookieName.length + 1, setCookie.indexOf(';'));
            }

            return { status: response.statusCode, body: response.json(), setCookie };
        };

        return {
            get: (url: string) => send('GET', url),
            post: (url: string, body?: unknown, contentType?: string) => send('POST', url, body, contentType),
            get token() {
                return token;
            },
            set token(value: string) {
                token = value;
            },
        };
    }

    // 게임 서버가 하는 일(apps/game-server/src/Accounts.cpp의 redeemTicket)
    const redeem = (ticket: string) =>
        inTransaction(pool, async (db) => {
            const { rows } = await db.query<{ account_id: string }>(
                'DELETE FROM login_tickets WHERE ticket_hash = $1 AND expires_at > now() RETURNING account_id',
                [hashToken(ticket)],
            );
            return rows[0] ? String(rows[0].account_id) : null;
        });

    it('refuses requests before login and bad requests', async () => {
        const guest = browser();
        expect((await guest.get('/auth/me')).status).toBe(401);
        expect((await guest.post('/auth/ticket')).status).toBe(401);
        expect(await guest.post('/auth/guest', {}, 'text/plain')).toMatchObject({ status: 415, body: { error: 'JsonRequired' } });
        expect((await guest.get('/auth/nothing')).body).toEqual({ error: 'NotFound' });
        expect(await guest.post('/auth/social', { provider: 0, credential: 'google:x' })).toMatchObject({ status: 400 });
        expect(await guest.post('/auth/social', { credential: 'google:x' })).toMatchObject({ status: 400 });
    });

    it('creates a guest, keeps it in an HttpOnly cookie and hands out one-time tickets', async () => {
        const guest = browser();
        const created = await guest.post('/auth/guest');
        expect(created.status).toBe(200);
        expect(created.body.account.provider).toBe(AuthProvider.Guest);
        expect(created.setCookie).toContain('HttpOnly');
        expect(created.setCookie).toContain('SameSite=Strict');
        expect(created.setCookie).toContain('Path=/auth');
        expect(guest.token).not.toBe('');
        const userId = created.body.account.userId as string;
        expect((await guest.get('/auth/me')).body.account.userId).toBe(userId);

        const ticket = (await guest.post('/auth/ticket')).body.ticket as string;
        expect(await redeem(ticket)).toBe(userId);
        expect(await redeem(ticket)).toBeNull();
    });

    it('logs in with Google, links a guest and logs out', async () => {
        const first = await browser().post('/auth/social', { provider: 1, credential: 'google:login' });
        expect(first.status).toBe(200);
        expect(first.body.account.provider).toBe(AuthProvider.Google);
        const again = await browser().post('/auth/social', { provider: 1, credential: 'google:login' });
        expect(again.body.account.userId).toBe(first.body.account.userId);
        expect((await browser().post('/auth/social', { provider: 1, credential: 'wrong' })).status).toBe(401);

        // 연동: 게스트 계정이 구글 계정으로 바뀌고 쿠키는 그대로 씀. 다시 하거나 남의 구글 계정이면 거절
        expect((await browser().post('/auth/link', { provider: 1, credential: 'google:linked' })).status).toBe(401);
        const guest = browser();
        const userId = (await guest.post('/auth/guest')).body.account.userId as string;
        const linked = await guest.post('/auth/link', { provider: 1, credential: 'google:linked' });
        expect(linked.body.account).toMatchObject({ userId, provider: AuthProvider.Google });
        expect((await guest.get('/auth/me')).body.account.provider).toBe(AuthProvider.Google);
        expect((await guest.post('/auth/link', { provider: 1, credential: 'google:linked' })).body).toEqual({ error: 'NotGuest' });

        const another = browser();
        await another.post('/auth/guest');
        expect((await another.post('/auth/link', { provider: 1, credential: 'google:linked' })).body).toEqual({
            error: 'AccountInUse',
        });
        expect((await browser().post('/auth/social', { provider: 1, credential: 'google:linked' })).body.account.userId).toBe(
            userId,
        );

        // 로그아웃하면 쿠키가 지워지고 그 토큰은 더는 쓸 수 없음
        const oldToken = guest.token;
        const logout = await guest.post('/auth/logout');
        expect(logout.status).toBe(200);
        expect(logout.setCookie).toMatch(/Max-Age=0|Expires=Thu, 01 Jan 1970/);
        guest.token = oldToken;
        expect((await guest.get('/auth/me')).status).toBe(401);
    });
});
