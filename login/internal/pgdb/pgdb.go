// Package pgdb는 PostgreSQL 접속 풀과 트랜잭션 도우미. 로그인 API 서버에 묶이지 않은 부품이라 나중에 다른 Go 서비스와 같이 쓸 곳으로 옮길 수 있음
package pgdb

import (
	"context"
	"errors"
	"fmt"

	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgconn"
	"github.com/jackc/pgx/v5/pgxpool"
)

// Connect는 접속 풀을 만들고 DB에 닿는지 한 번 확인함
func Connect(ctx context.Context, url string, maxConns int32) (*pgxpool.Pool, error) {
	cfg, err := pgxpool.ParseConfig(url)

	if err != nil {
		return nil, err
	}

	if maxConns > 0 {
		cfg.MaxConns = maxConns
	}

	pool, err := pgxpool.NewWithConfig(ctx, cfg)

	if err != nil {
		return nil, err
	}

	if err := pool.Ping(ctx); err != nil {
		pool.Close()
		return nil, err
	}

	return pool, nil
}

// InTx는 work를 한 트랜잭션 안에서 실행하고 커밋함. work가 에러를 돌려주면 되돌림
func InTx[T any](ctx context.Context, pool *pgxpool.Pool, work func(tx pgx.Tx) (T, error)) (T, error) {
	var result T
	err := pgx.BeginFunc(ctx, pool, func(tx pgx.Tx) error {
		var err error
		result, err = work(tx)
		return err
	})

	if err != nil {
		var zero T
		return zero, err
	}

	return result, nil
}

// IsUniqueViolation은 unique 제약 위반(23505)인지 알려 줌
func IsUniqueViolation(err error) bool {
	var pgErr *pgconn.PgError
	return errors.As(err, &pgErr) && pgErr.Code == "23505"
}

// Describe는 접속 문자열에서 비밀번호를 뺀 주소(로그용)
func Describe(pool *pgxpool.Pool) string {
	cfg := pool.Config().ConnConfig
	return fmt.Sprintf("%s:%d/%s", cfg.Host, cfg.Port, cfg.Database)
}
