// 로그인 API 서버. 모든 게임이 같이 쓰는 계정 DB로 게스트, 소셜(구글) 로그인과 계정 연동을 HTTP로 처리함
// 로그인에 성공하면 로그인 토큰을 HttpOnly 쿠키로 심고, 게임에 들어갈 때는 그 쿠키로 일회용 입장권을 받아 감
// 게임 서버는 입장권만 받으므로 쿠키나 소셜 로그인을 다루지 않음
//
// API (요청, 응답 본문은 JSON. POST는 Content-Type: application/json이어야 함)
//   GET  /auth/options 이 서버가 받는 로그인 방식 → 200 { guest: true|false, google: true|false }
//   GET  /auth/me      쿠키의 계정             → 200 { account } | 401 NotLoggedIn
//   POST /auth/guest   새 게스트 계정을 만듦     → 200 { account } + 쿠키 | 403 GuestLoginDisabled
//   POST /auth/social  { provider, credential } → 200 { account } + 쿠키 | 401 InvalidCredential
//   POST /auth/link    { provider, credential } → 200 { account } | 401 NotLoggedIn, InvalidCredential
//                                                 | 409 NotGuest, AccountInUse
//   POST /auth/ticket  게임 서버 입장권           → 200 { ticket, account } | 401 NotLoggedIn
//                                                 | 403 GuestLoginDisabled (게스트를 받지 않는 서버의 게스트 계정)
//   POST /auth/logout  쿠키의 로그인 토큰을 지움   → 200 {}
//   account = { "userId": "123"(문자열), "provider": 0 게스트 | 1 구글, "nickname": "" }
//   실패하면 { "error": "이름" }. 잘못된 요청은 400 BadRequest, JSON이 아니면 415 JsonRequired
//   DB나 그 소셜 로그인 설정이 없으면 503 Unavailable

import cookie from '@fastify/cookie';
import Fastify, { type FastifyInstance, type FastifyReply, type FastifyRequest } from 'fastify';
import type { Pool } from 'pg';

import {
    AuthProvider,
    convertGuest,
    createGuest,
    findByToken,
    inTransaction,
    isSocialProvider,
    issueTicket,
    issueToken,
    loginSocial,
    revokeToken,
} from './accounts.ts';
import type { SocialVerifier } from './google.ts';

export interface LoginAppOptions {
    pool: Pool;
    // 소셜 로그인 방식별 검증기. 없는 방식은 Unavailable
    verifiers: Partial<Record<AuthProvider, SocialVerifier>>;
    // HTTPS로 서비스하면 true. 쿠키에 Secure를 붙여 HTTPS로만 보내게 함
    secureCookie: boolean;
    ticketLifetimeSeconds: number;
    cookieLifetimeSeconds: number;
    // false면 게스트 계정을 새로 만들지 않고, 이미 있는 게스트 계정에도 입장권을 주지 않음
    // 게스트 계정은 소셜 계정으로 연동(/auth/link)하면 다시 들어올 수 있음
    allowGuests?: boolean;
    logger?: boolean;
}

export const cookieName = 'metaverse_login';
const maxCredentialBytes = 3072;

class HttpError extends Error {
    readonly status: number;
    readonly code: string;
    readonly clearCookie: boolean;

    constructor(status: number, code: string, clearCookie = false) {
        super(code);
        this.status = status;
        this.code = code;
        this.clearCookie = clearCookie;
    }
}

const notLoggedIn = () => new HttpError(401, 'NotLoggedIn', true);
const guestLoginDisabled = () => new HttpError(403, 'GuestLoginDisabled');

const socialBody = {
    type: 'object',
    required: ['provider', 'credential'],
    properties: {
        provider: { type: 'integer' },
        credential: { type: 'string', minLength: 1, maxLength: maxCredentialBytes },
    },
} as const;

interface SocialBody {
    provider: number;
    credential: string;
}

export function buildLoginApp(options: LoginAppOptions): FastifyInstance {
    const app = Fastify({ logger: options.logger ?? false, bodyLimit: 16 * 1024 });
    const { pool } = options;
    const allowGuests = options.allowGuests ?? true;

    app.register(cookie);

    const cookieOptions = {
        path: '/auth',
        httpOnly: true,
        sameSite: 'strict',
        secure: options.secureCookie,
    } as const;

    const setLoginCookie = (reply: FastifyReply, token: string) =>
        reply.setCookie(cookieName, token, { ...cookieOptions, maxAge: options.cookieLifetimeSeconds });

    const loginCookie = (request: FastifyRequest): string => request.cookies[cookieName] ?? '';

    const requireCookie = (request: FastifyRequest): string => {
        const token = loginCookie(request);

        if (!token) {
            throw notLoggedIn();
        }

        return token;
    };

    // 자격 증명을 검증하고 그 방식의 사용자 id(sub)를 돌려줌
    const verifySocial = async (body: SocialBody): Promise<{ provider: AuthProvider; subject: string }> => {
        if (!isSocialProvider(body.provider)) {
            throw new HttpError(400, 'BadRequest');
        }

        const verify = options.verifiers[body.provider];

        if (!verify) {
            throw new HttpError(503, 'Unavailable');
        }

        const result = await verify(body.credential);

        if (result.status === 'Unavailable') {
            app.log.warn(`social login unavailable: ${result.reason}`);
            throw new HttpError(503, 'Unavailable');
        }

        if (result.status === 'Invalid') {
            app.log.info(`invalid social credential: ${result.reason}`);
            throw new HttpError(401, 'InvalidCredential');
        }

        return { provider: body.provider, subject: result.subject };
    };

    app.setErrorHandler((error, _request, reply) => {
        if (error instanceof HttpError) {
            if (error.clearCookie) {
                reply.clearCookie(cookieName, cookieOptions);
            }

            return reply.code(error.status).send({ error: error.code });
        }

        const fastifyError = error as { code?: string; statusCode?: number; validation?: unknown };

        if (fastifyError.code === 'FST_ERR_CTP_INVALID_MEDIA_TYPE') {
            return reply.code(415).send({ error: 'JsonRequired' });
        }

        if (fastifyError.validation || (fastifyError.statusCode && fastifyError.statusCode < 500)) {
            return reply.code(400).send({ error: 'BadRequest' });
        }

        // DB에 닿지 못하는 등
        app.log.error(error);
        return reply.code(503).send({ error: 'Unavailable' });
    });

    // 다른 사이트의 폼은 JSON을 보낼 수 없음(보내려면 브라우저가 먼저 허락을 구함). SameSite 쿠키와 함께 CSRF를 막음
    app.addHook('onRequest', async (request, reply) => {
        if (request.method === 'POST' && !(request.headers['content-type'] ?? '').startsWith('application/json')) {
            return reply.code(415).send({ error: 'JsonRequired' });
        }
    });

    app.setNotFoundHandler((_request, reply) => reply.code(404).send({ error: 'NotFound' }));

    // 페이지가 로그인 버튼을 고를 때 씀. 쿠키가 없어도 됨
    app.get('/auth/options', async () => ({
        guest: allowGuests,
        google: options.verifiers[AuthProvider.Google] !== undefined,
    }));

    app.get('/auth/me', async (request) => {
        const token = requireCookie(request);
        const account = await inTransaction(pool, (db) => findByToken(db, token));

        if (!account) {
            throw notLoggedIn();
        }

        return { account };
    });

    app.post('/auth/guest', async (request, reply) => {
        if (!allowGuests) {
            throw guestLoginDisabled();
        }

        // 이 브라우저가 쓰던 로그인 토큰은 버림
        const oldToken = loginCookie(request);
        const { account, token } = await inTransaction(pool, async (db) => {
            if (oldToken) {
                await revokeToken(db, oldToken);
            }

            return createGuest(db);
        });

        app.log.info(`new guest account ${account.userId}`);
        setLoginCookie(reply, token);
        return { account };
    });

    app.post<{ Body: SocialBody }>('/auth/social', { schema: { body: socialBody } }, async (request, reply) => {
        const { provider, subject } = await verifySocial(request.body);
        const oldToken = loginCookie(request);

        // 처음 보는 소셜 계정이면 새 계정을 만듦. 이 브라우저가 쓰던 로그인 토큰은 버리고 새로 줌
        const { account, token } = await inTransaction(pool, async (db) => {
            if (oldToken) {
                await revokeToken(db, oldToken);
            }

            const account = await loginSocial(db, provider, subject);
            return { account, token: await issueToken(db, account.userId) };
        });

        setLoginCookie(reply, token);
        return { account };
    });

    app.post<{ Body: SocialBody }>('/auth/link', { schema: { body: socialBody } }, async (request) => {
        const token = requireCookie(request);
        const { provider, subject } = await verifySocial(request.body);

        // 게스트 계정이 소셜 계정으로 바뀜. 쿠키의 로그인 토큰은 그대로 씀
        const account = await inTransaction(pool, async (db) => {
            const account = await findByToken(db, token);

            if (!account) {
                throw notLoggedIn();
            }

            const outcome = await convertGuest(db, account.userId, provider, subject);

            if (outcome === 'NotGuest') {
                throw new HttpError(409, 'NotGuest');
            }

            if (outcome === 'InUse') {
                throw new HttpError(409, 'AccountInUse');
            }

            return { ...account, provider };
        });

        app.log.info(`user ${account.userId} linked a social account`);
        return { account };
    });

    app.post('/auth/ticket', async (request) => {
        const token = requireCookie(request);

        return inTransaction(pool, async (db) => {
            const account = await findByToken(db, token);

            if (!account) {
                throw notLoggedIn();
            }

            if (!allowGuests && account.provider === AuthProvider.Guest) {
                throw guestLoginDisabled();
            }

            return { ticket: await issueTicket(db, account.userId, options.ticketLifetimeSeconds), account };
        });
    });

    app.post('/auth/logout', async (request, reply) => {
        const token = loginCookie(request);

        if (token) {
            await inTransaction(pool, (db) => revokeToken(db, token));
        }

        reply.clearCookie(cookieName, cookieOptions);
        return {};
    });

    return app;
}
