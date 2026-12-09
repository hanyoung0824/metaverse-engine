// 계정 DB(database/schema.sql의 accounts, login_tokens, login_tickets) 작업
// 계정 하나에 로그인 수단 하나: (provider, subject)
//   게스트: (Guest, 처음 준 로그인 토큰의 SHA-256)
//   구글: (Google, 구글 sub)
// 로그인 토큰과 입장권은 해시만 저장하므로 DB가 새어도 그것으로 들어올 수 없음
// 게임 서버(C++)는 입장권을 쓰는 쪽만 가짐(apps/game-server/src/Accounts.cpp의 redeemTicket)

import { createHash, randomBytes } from 'node:crypto';

import type { Pool, PoolClient } from 'pg';

// DB auth_providers 번호, 엔진 프로토콜의 AuthProvider와 같아야 함
export const AuthProvider = { Guest: 0, Google: 1 } as const;
export type AuthProvider = (typeof AuthProvider)[keyof typeof AuthProvider];

export function isSocialProvider(provider: number): provider is AuthProvider {
    return provider === AuthProvider.Google;
}

export interface Account {
    userId: string; // bigint를 문자열로
    provider: AuthProvider;
    // 아직 정하지 않았으면 빈 문자열
    nickname: string;
}

// 새 로그인 토큰, 입장권(무작위 32바이트, base64url)
export function makeToken(): string {
    return randomBytes(32).toString('base64url');
}

// DB에 저장하는 해시(SHA-256, 16진수). 게임 서버의 hashToken과 같음
export function hashToken(token: string): string {
    return createHash('sha256').update(token).digest('hex');
}

// 한 트랜잭션 안에서 실행하고 커밋함. 예외가 나면 되돌림
export async function inTransaction<T>(pool: Pool, work: (db: PoolClient) => Promise<T>): Promise<T> {
    const db = await pool.connect();

    try {
        await db.query('BEGIN');
        const result = await work(db);
        await db.query('COMMIT');
        return result;
    } catch (error) {
        await db.query('ROLLBACK').catch(() => {});
        throw error;
    } finally {
        db.release();
    }
}

interface AccountRow {
    account_id: string;
    provider: number;
    nickname: string;
}

function toAccount(row: AccountRow): Account {
    return { userId: String(row.account_id), provider: row.provider as AuthProvider, nickname: row.nickname };
}

async function create(db: PoolClient, provider: AuthProvider, subject: string): Promise<Account> {
    const { rows } = await db.query<{ account_id: string }>(
        'INSERT INTO accounts (provider, subject, last_login) VALUES ($1, $2, now()) RETURNING account_id',
        [provider, subject],
    );
    return { userId: String(rows[0]!.account_id), provider, nickname: '' };
}

export async function issueToken(db: PoolClient, userId: string): Promise<string> {
    const token = makeToken();
    await db.query('INSERT INTO login_tokens (token_hash, account_id) VALUES ($1, $2)', [hashToken(token), userId]);
    return token;
}

// 새 게스트 계정과 그 계정의 로그인 토큰
export async function createGuest(db: PoolClient): Promise<{ account: Account; token: string }> {
    const token = makeToken();
    const hash = hashToken(token);
    const account = await create(db, AuthProvider.Guest, hash);
    await db.query('INSERT INTO login_tokens (token_hash, account_id) VALUES ($1, $2)', [hash, account.userId]);
    return { account, token };
}

// 소셜 계정으로 로그인. 처음 보는 계정이면 만듦
export async function loginSocial(db: PoolClient, provider: AuthProvider, subject: string): Promise<Account> {
    const { rows } = await db.query<AccountRow>(
        "UPDATE accounts SET last_login = now() WHERE provider = $1 AND subject = $2 " +
            "RETURNING account_id, provider, coalesce(nickname, '') AS nickname",
        [provider, subject],
    );
    return rows[0] ? toAccount(rows[0]) : create(db, provider, subject);
}

// 로그인 토큰의 계정. 찾으면 토큰의 마지막 사용 시각을 갱신함
export async function findByToken(db: PoolClient, token: string): Promise<Account | null> {
    const { rows } = await db.query<AccountRow>(
        'WITH used AS (UPDATE login_tokens SET last_used = now() WHERE token_hash = $1 RETURNING account_id) ' +
            "SELECT accounts.account_id, provider, coalesce(nickname, '') AS nickname " +
            'FROM accounts JOIN used ON accounts.account_id = used.account_id',
        [hashToken(token)],
    );
    return rows[0] ? toAccount(rows[0]) : null;
}

export async function revokeToken(db: PoolClient, token: string): Promise<void> {
    await db.query('DELETE FROM login_tokens WHERE token_hash = $1', [hashToken(token)]);
}

export type ConvertOutcome = 'Converted' | 'NotGuest' | 'InUse';

// 게스트 계정의 로그인 수단을 바꿈. 이미 준 로그인 토큰은 그대로 쓸 수 있음
export async function convertGuest(
    db: PoolClient,
    userId: string,
    provider: AuthProvider,
    subject: string,
): Promise<ConvertOutcome> {
    // 그 수단을 다른 계정이 쓰면 unique 위반이 트랜잭션 전체를 깨므로 세이브포인트 안에서 시도함
    await db.query('SAVEPOINT convert_guest');

    try {
        const { rowCount } = await db.query(
            'UPDATE accounts SET provider = $2, subject = $3 WHERE account_id = $1 AND provider = $4',
            [userId, provider, subject, AuthProvider.Guest],
        );
        await db.query('RELEASE SAVEPOINT convert_guest');
        return rowCount ? 'Converted' : 'NotGuest';
    } catch (error) {
        await db.query('ROLLBACK TO SAVEPOINT convert_guest');

        if ((error as { code?: string }).code === '23505') {
            return 'InUse';
        }

        throw error;
    }
}

// 이 계정의 게임 서버 입장권. 기한이 지난 입장권은 이때 지움
export async function issueTicket(db: PoolClient, userId: string, lifetimeSeconds: number): Promise<string> {
    await db.query('DELETE FROM login_tickets WHERE expires_at < now()');
    const ticket = makeToken();
    await db.query(
        'INSERT INTO login_tickets (ticket_hash, account_id, expires_at) VALUES ($1, $2, now() + make_interval(secs => $3))',
        [hashToken(ticket), userId, lifetimeSeconds],
    );
    return ticket;
}
