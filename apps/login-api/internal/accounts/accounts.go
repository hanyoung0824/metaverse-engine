// Package accounts는 계정 DB(database/schema.sql의 accounts, login_tokens, login_tickets) 작업
//
// 계정 하나에 로그인 수단 하나: (provider, subject)
//
//	게스트: (Guest, 처음 준 로그인 토큰의 SHA-256)
//	구글: (Google, 구글 sub)
//
// 로그인 토큰과 입장권은 해시만 저장하므로 DB가 새어도 그것으로 들어올 수 없음
// 게임 서버(C++)는 입장권을 쓰는 쪽만 가짐(apps/game-server/src/Accounts.cpp의 redeemTicket)
package accounts

import (
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"errors"

	"github.com/jackc/pgx/v5"

	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/pgdb"
)

// Provider는 DB auth_providers 번호. 엔진 프로토콜의 AuthProvider와 같아야 함
type Provider int16

const (
	Guest  Provider = 0
	Google Provider = 1
)

// IsSocial은 소셜 로그인 방식인지 알려 줌
func IsSocial(provider Provider) bool {
	return provider == Google
}

// Account는 API가 돌려주는 계정. JSON 모양은 클라이언트(packages/client-sdk/src/auth.ts)와 맞춤
type Account struct {
	UserID   int64    `json:"userId,string"` // JSON에서는 문자열(bigint가 JS number를 넘을 수 있음)
	Provider Provider `json:"provider"`
	// 아직 정하지 않았으면 빈 문자열
	Nickname string `json:"nickname"`
}

// TokenLimits는 로그인 토큰을 쓸 수 있는 기간
// 마지막으로 쓴 뒤 IdleSeconds가 지나거나 만든 뒤 LifetimeSeconds가 지나면 그 토큰으로는 들어올 수 없음
type TokenLimits struct {
	IdleSeconds     int64
	LifetimeSeconds int64
}

// DefaultTokenLimits: 30일 안 쓰면, 또는 만든 지 1년이 지나면 끝남
var DefaultTokenLimits = TokenLimits{IdleSeconds: 30 * 24 * 60 * 60, LifetimeSeconds: 365 * 24 * 60 * 60}

// MakeToken은 새 로그인 토큰, 입장권(무작위 32바이트, base64url)
func MakeToken() string {
	bytes := make([]byte, 32)
	_, _ = rand.Read(bytes) // crypto/rand.Read는 실패하지 않음
	return base64.RawURLEncoding.EncodeToString(bytes)
}

// HashToken은 DB에 저장하는 해시(SHA-256, 16진수). 게임 서버의 hashToken과 같음
func HashToken(token string) string {
	sum := sha256.Sum256([]byte(token))
	return hex.EncodeToString(sum[:])
}

func create(ctx context.Context, tx pgx.Tx, provider Provider, subject string) (Account, error) {
	var id int64
	err := tx.QueryRow(ctx,
		"INSERT INTO accounts (provider, subject, last_login) VALUES ($1, $2, now()) RETURNING account_id",
		provider, subject).Scan(&id)

	if err != nil {
		return Account{}, err
	}

	return Account{UserID: id, Provider: provider}, nil
}

// DeleteExpiredTokens는 쓸 수 있는 기간이 지난 로그인 토큰을 지움. 새 토큰을 줄 때 같이 부름
func DeleteExpiredTokens(ctx context.Context, tx pgx.Tx, limits TokenLimits) error {
	_, err := tx.Exec(ctx,
		"DELETE FROM login_tokens WHERE last_used <= now() - make_interval(secs => $1) "+
			"OR created_at <= now() - make_interval(secs => $2)",
		float64(limits.IdleSeconds), float64(limits.LifetimeSeconds))
	return err
}

// IssueToken은 이 계정에 새 로그인 토큰을 줌
func IssueToken(ctx context.Context, tx pgx.Tx, userID int64) (string, error) {
	token := MakeToken()
	_, err := tx.Exec(ctx, "INSERT INTO login_tokens (token_hash, account_id) VALUES ($1, $2)", HashToken(token), userID)
	return token, err
}

// CreateGuest는 새 게스트 계정과 그 계정의 로그인 토큰
func CreateGuest(ctx context.Context, tx pgx.Tx) (Account, string, error) {
	token := MakeToken()
	hash := HashToken(token)
	account, err := create(ctx, tx, Guest, hash)

	if err != nil {
		return Account{}, "", err
	}

	_, err = tx.Exec(ctx, "INSERT INTO login_tokens (token_hash, account_id) VALUES ($1, $2)", hash, account.UserID)
	return account, token, err
}

// LoginSocial은 소셜 계정으로 로그인. 처음 보는 계정이면 만듦
func LoginSocial(ctx context.Context, tx pgx.Tx, provider Provider, subject string) (Account, error) {
	account, err := scanAccount(tx.QueryRow(ctx,
		"UPDATE accounts SET last_login = now() WHERE provider = $1 AND subject = $2 "+
			"RETURNING account_id, provider, coalesce(nickname, '')",
		provider, subject))

	if errors.Is(err, pgx.ErrNoRows) {
		return create(ctx, tx, provider, subject)
	}

	return account, err
}

// FindByToken은 로그인 토큰의 계정. 쓸 수 있는 기간 안의 토큰이면 마지막 사용 시각을 갱신함
// 없거나 기간이 지났으면 found가 false
func FindByToken(ctx context.Context, tx pgx.Tx, token string, limits TokenLimits) (account Account, found bool, err error) {
	account, err = scanAccount(tx.QueryRow(ctx,
		"WITH used AS (UPDATE login_tokens SET last_used = now() WHERE token_hash = $1 "+
			"AND last_used > now() - make_interval(secs => $2) AND created_at > now() - make_interval(secs => $3) "+
			"RETURNING account_id) "+
			"SELECT accounts.account_id, provider, coalesce(nickname, '') "+
			"FROM accounts JOIN used ON accounts.account_id = used.account_id",
		HashToken(token), float64(limits.IdleSeconds), float64(limits.LifetimeSeconds)))

	if errors.Is(err, pgx.ErrNoRows) {
		return Account{}, false, nil
	}

	return account, err == nil, err
}

// RevokeToken은 로그인 토큰을 지움
func RevokeToken(ctx context.Context, tx pgx.Tx, token string) error {
	_, err := tx.Exec(ctx, "DELETE FROM login_tokens WHERE token_hash = $1", HashToken(token))
	return err
}

// ConvertOutcome은 ConvertGuest의 결과
type ConvertOutcome int

const (
	Converted ConvertOutcome = iota
	NotGuest
	InUse
)

// ConvertGuest는 게스트 계정의 로그인 수단을 바꿈. 이미 준 로그인 토큰은 그대로 쓸 수 있음
func ConvertGuest(ctx context.Context, tx pgx.Tx, userID int64, provider Provider, subject string) (ConvertOutcome, error) {
	// 그 수단을 다른 계정이 쓰면 unique 위반이 트랜잭션 전체를 깨므로 세이브포인트(중첩 트랜잭션) 안에서 시도함
	savepoint, err := tx.Begin(ctx)

	if err != nil {
		return 0, err
	}

	tag, err := savepoint.Exec(ctx,
		"UPDATE accounts SET provider = $2, subject = $3 WHERE account_id = $1 AND provider = $4",
		userID, provider, subject, Guest)

	if err != nil {
		_ = savepoint.Rollback(ctx)

		if pgdb.IsUniqueViolation(err) {
			return InUse, nil
		}

		return 0, err
	}

	if err := savepoint.Commit(ctx); err != nil {
		return 0, err
	}

	if tag.RowsAffected() == 0 {
		return NotGuest, nil
	}

	return Converted, nil
}

// IssueTicket은 이 계정의 게임 서버 입장권. 기한이 지난 입장권은 이때 지움
func IssueTicket(ctx context.Context, tx pgx.Tx, userID int64, lifetimeSeconds int64) (string, error) {
	if _, err := tx.Exec(ctx, "DELETE FROM login_tickets WHERE expires_at < now()"); err != nil {
		return "", err
	}

	ticket := MakeToken()
	_, err := tx.Exec(ctx,
		"INSERT INTO login_tickets (ticket_hash, account_id, expires_at) VALUES ($1, $2, now() + make_interval(secs => $3))",
		HashToken(ticket), userID, float64(lifetimeSeconds))
	return ticket, err
}

func scanAccount(row pgx.Row) (Account, error) {
	var account Account

	if err := row.Scan(&account.UserID, &account.Provider, &account.Nickname); err != nil {
		return Account{}, err
	}

	return account, nil
}
