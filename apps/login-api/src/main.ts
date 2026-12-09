// 로그인 API 서버 실행: npm start -- <config>   (개발은 deploy/dev/start.sh가 deploy/dev/login-api-config.jsonc로 띄움)
//
// 설정 파일 (모르는 키가 있으면 오타로 보고 시작하지 않음)
//   "listen": { "address": "127.0.0.1", "port": 8080 }   웹 서버(개발 중에는 Vite)가 /auth를 이 주소로 넘겨 줌
//   "database": { "account": ... }   계정 DB 접속 문자열. 환경 변수 ACCOUNT_DATABASE_URL이 있으면 그 값이 우선
//   "auth": { "google": { "clientId": ... } }   있으면 구글 로그인을 받음. 구글 클라우드 콘솔의 OAuth 웹 클라이언트 ID
//                                               환경 변수 GOOGLE_LOGIN_CLIENT_ID가 있으면 그 값이 우선
//   "auth": { "guest": { "enabled": true } }   false면 게스트 계정을 새로 만들지 않고 이미 있는 게스트 계정도 입장시키지 않음
//                                              (소셜 계정으로 연동하면 다시 들어올 수 있음). 없으면 true
//   "cookie": { "secure": false }   HTTPS로 서비스하면 true
//   "ticketLifetimeSeconds": 60   게임 서버 입장권을 쓸 수 있는 시간

import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

import pg from 'pg';

import { AuthProvider } from './accounts.ts';
import { buildLoginApp } from './app.ts';
import { makeGoogleVerifier } from './google.ts';

interface Config {
    listen?: { address?: string; port?: number };
    database?: { account?: string };
    auth?: { google?: { clientId?: string }; guest?: { enabled?: boolean } };
    cookie?: { secure?: boolean };
    ticketLifetimeSeconds?: number;
}

const knownKeys = new Set(['listen', 'database', 'auth', 'cookie', 'ticketLifetimeSeconds']);

// // 주석과 /* */ 주석을 지움(JSONC). 문자열 안의 //는 남김
function parseJsonc(text: string): unknown {
    return JSON.parse(text.replace(/("(?:\\.|[^"\\])*")|\/\/[^\n]*|\/\*[\s\S]*?\*\//g, (_match, string) => string ?? ''));
}

function readConfig(path: string): Config {
    const config = parseJsonc(readFileSync(path, 'utf8'));

    if (typeof config !== 'object' || config === null || Array.isArray(config)) {
        throw new Error('must be an object');
    }

    for (const key of Object.keys(config)) {
        if (!knownKeys.has(key)) {
            throw new Error(`unknown key "${key}"`);
        }
    }

    return config as Config;
}

const configPath = process.argv[2] ?? fileURLToPath(new URL('../../../deploy/dev/login-api-config.jsonc', import.meta.url));
let config: Config;

try {
    config = readConfig(configPath);
} catch (error) {
    console.error(`config ${configPath}: ${error instanceof Error ? error.message : String(error)}`);
    process.exit(1);
}

const databaseUrl = process.env.ACCOUNT_DATABASE_URL || config.database?.account;

if (!databaseUrl) {
    console.error('login-api: no account database configured');
    process.exit(1);
}

const pool = new pg.Pool({ connectionString: databaseUrl, max: 10 });

// 시작할 때 DB에 닿는지 확인함
try {
    await pool.query('SELECT 1');
} catch (error) {
    console.error(`login-api: cannot connect to the account database: ${String(error)}`);
    process.exit(1);
}

const googleClientId = process.env.GOOGLE_LOGIN_CLIENT_ID || config.auth?.google?.clientId || '';
const app = buildLoginApp({
    pool,
    verifiers: googleClientId ? { [AuthProvider.Google]: makeGoogleVerifier(googleClientId) } : {},
    secureCookie: config.cookie?.secure ?? false,
    ticketLifetimeSeconds: config.ticketLifetimeSeconds ?? 60,
    cookieLifetimeSeconds: 365 * 24 * 60 * 60,
    allowGuests: config.auth?.guest?.enabled ?? true,
    logger: true,
});

const address = config.listen?.address ?? '127.0.0.1';
const port = config.listen?.port ?? 8080;
await app.listen({ host: address, port });
app.log.info(`Google login is ${googleClientId ? 'on' : 'off'}, guest login is ${(config.auth?.guest?.enabled ?? true) ? 'on' : 'off'}`);

// Ctrl+C, SIGTERM으로 멈춤
for (const signal of ['SIGINT', 'SIGTERM'] as const) {
    process.once(signal, () => {
        void app.close().then(() => pool.end());
    });
}
