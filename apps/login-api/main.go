// 로그인 API 서버 실행: go run . <config>   (개발은 deploy/dev/start.sh가 빌드해서 deploy/dev/login-api-config.jsonc로 띄움)
// 입장권 키 만들기: go run . keygen   (도커: docker run --rm <login-api 이미지> keygen)
// API는 internal/api/api.go 맨 위
//
// 환경 변수
//
//	TICKET_SIGNING_KEY   입장권 서명 키(keygen의 첫 줄). 비밀 값이라 설정 파일에 두지 않음. 없으면 시작하지 않음
//	                     짝인 공개 키는 각 게임 서버의 TICKET_PUBLIC_KEYS에 넣음
//
// 설정 파일 (JSONC. 모르는 키가 있으면 오타로 보고 시작하지 않음)
//
//	"listen": { "address": "127.0.0.1", "port": 8080 }   웹 서버(개발 중에는 Vite)가 /auth를 이 주소로 넘겨 줌
//	"database": { "account": ... }   계정 DB 접속 문자열. 환경 변수 ACCOUNT_DATABASE_URL이 있으면 그 값이 우선
//	"auth": { "google": { "clientId": ... } }   있으면 구글 로그인을 받음. 구글 클라우드 콘솔의 OAuth 웹 클라이언트 ID
//	                                            환경 변수 GOOGLE_LOGIN_CLIENT_ID가 있으면 그 값이 우선
//	"auth": { "guest": { "enabled": true } }   false면 게스트 계정을 새로 만들지 않고 이미 있는 게스트 계정도 입장시키지 않음
//	                                           (소셜 계정으로 연동하면 다시 들어올 수 있음). 없으면 true
//	"cookie": { "secure": false }   HTTPS로 서비스하면 true
//	"services": ["marmalade-street"]   입장권을 주는 서비스 이름들. 이 계정 DB를 같이 쓰는 게임마다 하나
//	                                   환경 변수 LOGIN_SERVICES(쉼표로 구분)가 있으면 그 값이 우선
//	"ticketLifetimeSeconds": 60   게임 서버 입장권을 쓸 수 있는 시간(1~600초)
//	"loginTokenIdleSeconds": 2592000   로그인 토큰을 이만큼(기본 30일) 쓰지 않으면 더는 받지 않음
//	"loginTokenLifetimeSeconds": 31536000   로그인 토큰은 만든 뒤 이만큼(기본 1년)만 받음. 쿠키 수명(Max-Age)도 이 값
package main

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net"
	"net/http"
	"os"
	"os/signal"
	"strconv"
	"strings"
	"syscall"
	"time"

	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/accounts"
	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/api"
	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/config"
	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/google"
	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/pgdb"
	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/ticket"
)

type settings struct {
	Listen struct {
		Address *string `json:"address"`
		Port    *int    `json:"port"`
	} `json:"listen"`
	Database struct {
		Account string `json:"account"`
	} `json:"database"`
	Auth struct {
		Google struct {
			ClientID string `json:"clientId"`
		} `json:"google"`
		Guest struct {
			Enabled *bool `json:"enabled"`
		} `json:"guest"`
	} `json:"auth"`
	Cookie struct {
		Secure bool `json:"secure"`
	} `json:"cookie"`
	Services                  []string `json:"services"`
	TicketLifetimeSeconds     *int64   `json:"ticketLifetimeSeconds"`
	LoginTokenIdleSeconds     *int64   `json:"loginTokenIdleSeconds"`
	LoginTokenLifetimeSeconds *int64   `json:"loginTokenLifetimeSeconds"`
}

var knownKeys = []string{
	"listen", "database", "auth", "cookie", "services", "ticketLifetimeSeconds", "loginTokenIdleSeconds",
	"loginTokenLifetimeSeconds",
}

func or[T any](value *T, fallback T) T {
	if value != nil {
		return *value
	}

	return fallback
}

func main() {
	if len(os.Args) == 2 && os.Args[1] == "keygen" {
		signingKey, publicKey := ticket.GenerateKey()
		fmt.Printf("TICKET_SIGNING_KEY=%s\nTICKET_PUBLIC_KEY=%s\n", signingKey, publicKey)
		return
	}

	logger := slog.New(slog.NewJSONHandler(os.Stdout, nil))

	if err := run(logger); err != nil {
		logger.Error(err.Error())
		os.Exit(1)
	}
}

func run(logger *slog.Logger) error {
	configPath := "../../deploy/dev/login-api-config.jsonc"

	if len(os.Args) > 1 {
		configPath = os.Args[1]
	}

	var cfg settings

	if err := config.Load(configPath, knownKeys, &cfg); err != nil {
		return fmt.Errorf("config %s: %w", configPath, err)
	}

	limits := accounts.TokenLimits{
		IdleSeconds:     or(cfg.LoginTokenIdleSeconds, accounts.DefaultTokenLimits.IdleSeconds),
		LifetimeSeconds: or(cfg.LoginTokenLifetimeSeconds, accounts.DefaultTokenLimits.LifetimeSeconds),
	}

	if limits.IdleSeconds <= 0 || limits.LifetimeSeconds <= 0 {
		return fmt.Errorf("config %s: loginTokenIdleSeconds and loginTokenLifetimeSeconds must be positive", configPath)
	}

	lifetime := or(cfg.TicketLifetimeSeconds, 60)

	if lifetime <= 0 || lifetime > int64(ticket.MaxLifetime/time.Second) {
		return fmt.Errorf("config %s: ticketLifetimeSeconds must be 1 to %d", configPath, int64(ticket.MaxLifetime/time.Second))
	}

	services := cfg.Services

	if list := config.Env("LOGIN_SERVICES", ""); list != "" {
		services = strings.Split(list, ",")
	}

	for i, service := range services {
		services[i] = strings.TrimSpace(service)

		if !ticket.ValidService(services[i]) {
			return fmt.Errorf("config %s: invalid service name %q (lowercase letters, digits and -)", configPath, services[i])
		}
	}

	signer, err := ticket.ParseSigningKey(config.Env("TICKET_SIGNING_KEY", ""))

	if err != nil {
		return fmt.Errorf("TICKET_SIGNING_KEY: %w", err)
	}

	databaseURL := config.Env("ACCOUNT_DATABASE_URL", cfg.Database.Account)

	if databaseURL == "" {
		return errors.New("login-api: no account database configured")
	}

	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()

	// 시작할 때 DB에 닿는지 확인함
	connectCtx, cancel := context.WithTimeout(ctx, 15*time.Second)
	pool, err := pgdb.Connect(connectCtx, databaseURL, 10)
	cancel()

	if err != nil {
		return fmt.Errorf("login-api: cannot connect to the account database: %w", err)
	}

	defer pool.Close()

	googleClientID := config.Env("GOOGLE_LOGIN_CLIENT_ID", cfg.Auth.Google.ClientID)
	verifiers := map[accounts.Provider]google.Verifier{}

	if googleClientID != "" {
		verifiers[accounts.Google] = google.NewVerifier(googleClientID, google.Options{})
	}

	allowGuests := or(cfg.Auth.Guest.Enabled, true)
	handler := api.New(api.Options{
		Pool:                  pool,
		Verifiers:             verifiers,
		SecureCookie:          cfg.Cookie.Secure,
		TicketSigner:          signer,
		TicketLifetimeSeconds: lifetime,
		Services:              services,
		TokenLimits:           limits,
		AllowGuests:           allowGuests,
		Logger:                logger,
	})

	address := net.JoinHostPort(or(cfg.Listen.Address, "127.0.0.1"), strconv.Itoa(or(cfg.Listen.Port, 8080)))
	server := &http.Server{
		Addr:              address,
		Handler:           handler,
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       30 * time.Second,
		WriteTimeout:      30 * time.Second,
		IdleTimeout:       120 * time.Second,
	}
	listener, err := net.Listen("tcp", address)

	if err != nil {
		return err
	}

	logger.Info("login-api listening", "address", address, "database", pgdb.Describe(pool),
		"google", googleClientID != "", "guest", allowGuests, "services", services, "ticketKey", signer.PublicKey(),
		"tokenIdleSeconds", limits.IdleSeconds, "tokenLifetimeSeconds", limits.LifetimeSeconds)

	errs := make(chan error, 1)
	go func() { errs <- server.Serve(listener) }()

	// Ctrl+C, SIGTERM으로 멈춤
	select {
	case err := <-errs:
		return err
	case <-ctx.Done():
	}

	shutdownCtx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	return server.Shutdown(shutdownCtx)
}
