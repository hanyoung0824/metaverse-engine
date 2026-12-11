// Package api는 로그인 API의 HTTP 처리. 모든 서비스(게임)가 같이 쓰는 계정 DB로 게스트, 소셜(구글) 로그인과 계정 연동을 처리함
// 로그인에 성공하면 로그인 토큰을 HttpOnly 쿠키로 심고, 게임에 들어갈 때는 그 쿠키로 서비스 하나용 입장권을 받아 감
// 입장권은 서명한 값이라(internal/ticket) 게임 서버는 공개 키로 확인만 하고 계정 DB에 닿지 않음
//
// API (요청, 응답 본문은 JSON. POST는 Content-Type: application/json이어야 함)
//
//	GET  /auth/options 이 서버가 받는 로그인 방식 → 200 { guest: true|false, google: true|false }
//	GET  /auth/me      쿠키의 계정             → 200 { account } | 401 NotLoggedIn
//	POST /auth/guest   새 게스트 계정을 만듦     → 200 { account } + 쿠키 | 403 GuestLoginDisabled
//	POST /auth/social  { provider, credential } → 200 { account } + 쿠키 | 401 InvalidCredential
//	POST /auth/link    { provider, credential } → 200 { account } | 401 NotLoggedIn, InvalidCredential
//	                                              | 409 NotGuest, AccountInUse
//	POST /auth/ticket  { service }  게임 서버 입장권 → 200 { ticket, account } | 401 NotLoggedIn
//	                                              | 400 UnknownService (이 서버가 입장권을 주지 않는 서비스)
//	                                              | 403 GuestLoginDisabled (게스트를 받지 않는 서버의 게스트 계정)
//	POST /auth/logout  쿠키의 로그인 토큰을 지움   → 200 {}
//	account = { "userId": "123"(문자열), "provider": 0 게스트 | 1 구글 }. 닉네임은 서비스마다 달라 게임 서버가 알려 줌
//	실패하면 { "error": "이름" }. 잘못된 요청은 400 BadRequest, JSON이 아니면 415 JsonRequired, 없는 주소는 404 NotFound
//	DB나 그 소셜 로그인 설정이 없으면 503 Unavailable
//
// 로그인 토큰은 마지막으로 쓴 뒤 TokenLimits.IdleSeconds(기본 30일)가 지나거나 만든 뒤 TokenLimits.LifetimeSeconds(기본 1년)가
// 지나면 서버가 받지 않음(401 NotLoggedIn, 쿠키도 지움). 쿠키 자체의 수명(Max-Age)은 LifetimeSeconds
package api

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"io"
	"log/slog"
	"mime"
	"net/http"
	"slices"
	"strconv"
	"strings"
	"time"
	"unicode/utf8"

	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgxpool"

	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/accounts"
	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/google"
	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/pgdb"
	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/ticket"
)

// CookieName은 로그인 토큰을 담는 쿠키
const CookieName = "metaverse_login"

const (
	cookiePath         = "/auth"
	maxCredentialChars = 3072
	maxBodyBytes       = 16 * 1024
)

// Options는 로그인 API 설정
type Options struct {
	Pool *pgxpool.Pool
	// 소셜 로그인 방식별 검증기. 없는 방식은 Unavailable
	Verifiers map[accounts.Provider]google.Verifier
	// HTTPS로 서비스하면 true. 쿠키에 Secure를 붙여 HTTPS로만 보내게 함
	SecureCookie bool
	// 입장권 서명 키. 없으면 입장권을 주지 않음(Unavailable)
	TicketSigner          ticket.Signer
	TicketLifetimeSeconds int64
	// 입장권을 주는 서비스 이름들(ticket.ValidService). 여기 없는 서비스는 UnknownService
	Services    []string
	TokenLimits accounts.TokenLimits
	// false면 게스트 계정을 새로 만들지 않고, 이미 있는 게스트 계정에도 입장권을 주지 않음
	// 게스트 계정은 소셜 계정으로 연동(/auth/link)하면 다시 들어올 수 있음
	AllowGuests bool
	Logger      *slog.Logger
}

type httpError struct {
	status      int
	code        string
	clearCookie bool
}

func (e *httpError) Error() string { return e.code }

var (
	errNotLoggedIn        = &httpError{http.StatusUnauthorized, "NotLoggedIn", true}
	errGuestLoginDisabled = &httpError{http.StatusForbidden, "GuestLoginDisabled", false}
	errBadRequest         = &httpError{http.StatusBadRequest, "BadRequest", false}
	errJSONRequired       = &httpError{http.StatusUnsupportedMediaType, "JsonRequired", false}
	errNotFound           = &httpError{http.StatusNotFound, "NotFound", false}
	errUnknownService     = &httpError{http.StatusBadRequest, "UnknownService", false}
	errUnavailable        = &httpError{http.StatusServiceUnavailable, "Unavailable", false}
)

// request는 처리기가 받는 것. body는 POST의 JSON 본문
type request struct {
	*http.Request
	w    http.ResponseWriter
	body json.RawMessage
}

type handler func(r *request) (any, error)

type server struct {
	Options
	// 주소 맞추기에만 씀. 패턴으로 handlers에서 처리기를 찾음
	mux      *http.ServeMux
	handlers map[string]handler
}

// New는 로그인 API HTTP 처리기를 만듦
func New(options Options) http.Handler {
	if options.Logger == nil {
		options.Logger = slog.New(slog.DiscardHandler)
	}

	if options.TokenLimits == (accounts.TokenLimits{}) {
		options.TokenLimits = accounts.DefaultTokenLimits
	}

	s := &server{Options: options, mux: http.NewServeMux(), handlers: map[string]handler{}}
	s.route("GET /auth/options", s.options)
	s.route("GET /auth/me", s.me)
	s.route("POST /auth/guest", s.guest)
	s.route("POST /auth/social", s.social)
	s.route("POST /auth/link", s.link)
	s.route("POST /auth/ticket", s.ticket)
	s.route("POST /auth/logout", s.logout)
	return s
}

func (s *server) route(pattern string, h handler) {
	s.mux.Handle(pattern, http.NotFoundHandler())
	s.handlers[pattern] = h
}

// ServeHTTP는 처리기 앞뒤의 공통 일: CSRF 검사, 404, 본문 읽기, 에러 응답, 접속 기록
func (s *server) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	start := time.Now()
	recorder := &statusRecorder{ResponseWriter: w, status: http.StatusOK}
	defer func() {
		if recovered := recover(); recovered != nil {
			s.Logger.Error("panic", "error", recovered, "path", r.URL.Path)
			s.writeError(recorder, errUnavailable)
		}

		s.Logger.Info("request", "method", r.Method, "url", r.URL.RequestURI(), "status", recorder.status,
			"ms", time.Since(start).Milliseconds())
	}()

	// 다른 사이트의 폼은 JSON을 보낼 수 없음(보내려면 브라우저가 먼저 허락을 구함). SameSite 쿠키와 함께 CSRF를 막음
	if r.Method == http.MethodPost && !strings.HasPrefix(r.Header.Get("Content-Type"), "application/json") {
		s.writeError(recorder, errJSONRequired)
		return
	}

	_, pattern := s.mux.Handler(r)
	h := s.handlers[pattern]

	if h == nil {
		s.writeError(recorder, errNotFound)
		return
	}

	req := &request{Request: r, w: recorder}

	if r.Method == http.MethodPost {
		if mediaType, _, err := mime.ParseMediaType(r.Header.Get("Content-Type")); err != nil || mediaType != "application/json" {
			s.writeError(recorder, errJSONRequired)
			return
		}

		body, err := io.ReadAll(http.MaxBytesReader(recorder, r.Body, maxBodyBytes))

		if err != nil || !json.Valid(body) {
			s.writeError(recorder, errBadRequest)
			return
		}

		req.body = body
	}

	result, err := h(req)

	if err != nil {
		var httpErr *httpError

		if !errors.As(err, &httpErr) {
			// DB에 닿지 못하는 등
			s.Logger.Error("request failed", "path", r.URL.Path, "error", err)
			httpErr = errUnavailable
		}

		s.writeError(recorder, httpErr)
		return
	}

	writeJSON(recorder, http.StatusOK, result)
}

func (s *server) writeError(w http.ResponseWriter, err *httpError) {
	if err.clearCookie {
		s.clearLoginCookie(w)
	}

	writeJSON(w, err.status, map[string]string{"error": err.code})
}

func writeJSON(w http.ResponseWriter, status int, value any) {
	var body bytes.Buffer
	encoder := json.NewEncoder(&body)
	encoder.SetEscapeHTML(false)

	if err := encoder.Encode(value); err != nil {
		status = http.StatusServiceUnavailable
		body.Reset()
		body.WriteString(`{"error":"Unavailable"}`)
	}

	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(status)
	_, _ = w.Write(bytes.TrimSuffix(body.Bytes(), []byte("\n")))
}

type statusRecorder struct {
	http.ResponseWriter
	status int
}

func (r *statusRecorder) WriteHeader(status int) {
	r.status = status
	r.ResponseWriter.WriteHeader(status)
}

func (s *server) loginCookie(value string, maxAge int) *http.Cookie {
	return &http.Cookie{
		Name:     CookieName,
		Value:    value,
		Path:     cookiePath,
		MaxAge:   maxAge,
		HttpOnly: true,
		Secure:   s.SecureCookie,
		SameSite: http.SameSiteStrictMode,
	}
}

func (s *server) setLoginCookie(w http.ResponseWriter, token string) {
	http.SetCookie(w, s.loginCookie(token, int(s.TokenLimits.LifetimeSeconds)))
}

func (s *server) clearLoginCookie(w http.ResponseWriter) {
	cookie := s.loginCookie("", -1) // Max-Age=0
	cookie.Expires = time.Unix(0, 0)
	http.SetCookie(w, cookie)
}

// cookieToken은 쿠키의 로그인 토큰. 없으면 빈 문자열
func cookieToken(r *request) string {
	if cookie, err := r.Cookie(CookieName); err == nil {
		return cookie.Value
	}

	return ""
}

func requireCookie(r *request) (string, error) {
	if token := cookieToken(r); token != "" {
		return token, nil
	}

	return "", errNotLoggedIn
}

func (s *server) inTx(ctx context.Context, work func(tx pgx.Tx) (any, error)) (any, error) {
	return pgdb.InTx(ctx, s.Pool, work)
}

// 페이지가 로그인 버튼을 고를 때 씀. 쿠키가 없어도 됨
func (s *server) options(*request) (any, error) {
	return struct {
		Guest  bool `json:"guest"`
		Google bool `json:"google"`
	}{s.AllowGuests, s.Verifiers[accounts.Google] != nil}, nil
}

type accountResponse struct {
	Account accounts.Account `json:"account"`
}

func (s *server) me(r *request) (any, error) {
	token, err := requireCookie(r)

	if err != nil {
		return nil, err
	}

	return s.inTx(r.Context(), func(tx pgx.Tx) (any, error) {
		account, found, err := accounts.FindByToken(r.Context(), tx, token, s.TokenLimits)

		if err != nil {
			return nil, err
		}

		if !found {
			return nil, errNotLoggedIn
		}

		return accountResponse{account}, nil
	})
}

func (s *server) guest(r *request) (any, error) {
	if !s.AllowGuests {
		return nil, errGuestLoginDisabled
	}

	// 이 브라우저가 쓰던 로그인 토큰은 버림
	oldToken := cookieToken(r)
	var token string
	result, err := s.inTx(r.Context(), func(tx pgx.Tx) (any, error) {
		if oldToken != "" {
			if err := accounts.RevokeToken(r.Context(), tx, oldToken); err != nil {
				return nil, err
			}
		}

		if err := accounts.DeleteExpiredTokens(r.Context(), tx, s.TokenLimits); err != nil {
			return nil, err
		}

		account, newToken, err := accounts.CreateGuest(r.Context(), tx)
		token = newToken
		return accountResponse{account}, err
	})

	if err != nil {
		return nil, err
	}

	s.Logger.Info("new guest account", "userId", result.(accountResponse).Account.UserID)
	s.setLoginCookie(r.w, token)
	return result, nil
}

type socialBody struct {
	provider   accounts.Provider
	credential string
}

// parseSocialBody는 { provider: 정수, credential: 1~3072자 문자열 }만 받음
func parseSocialBody(body json.RawMessage) (socialBody, error) {
	var fields map[string]json.RawMessage

	if err := json.Unmarshal(body, &fields); err != nil || fields == nil {
		return socialBody{}, errBadRequest
	}

	var provider json.Number
	var credential string
	decoder := json.NewDecoder(strings.NewReader(string(fields["provider"])))
	decoder.UseNumber()

	if fields["provider"] == nil || decoder.Decode(&provider) != nil {
		return socialBody{}, errBadRequest
	}

	number, err := strconv.ParseInt(provider.String(), 10, 16)

	if err != nil {
		// 1.0처럼 정수 값인 실수도 받음
		value, floatErr := provider.Float64()

		if floatErr != nil || value != float64(int16(value)) {
			return socialBody{}, errBadRequest
		}

		number = int64(value)
	}

	if fields["credential"] == nil || json.Unmarshal(fields["credential"], &credential) != nil {
		return socialBody{}, errBadRequest
	}

	if length := utf8.RuneCountInString(credential); length < 1 || length > maxCredentialChars {
		return socialBody{}, errBadRequest
	}

	return socialBody{accounts.Provider(number), credential}, nil
}

// verifySocial은 자격 증명을 검증하고 그 방식의 사용자 id(sub)를 돌려줌
func (s *server) verifySocial(ctx context.Context, body json.RawMessage) (accounts.Provider, string, error) {
	social, err := parseSocialBody(body)

	if err != nil {
		return 0, "", err
	}

	if !accounts.IsSocial(social.provider) {
		return 0, "", errBadRequest
	}

	verify := s.Verifiers[social.provider]

	if verify == nil {
		return 0, "", errUnavailable
	}

	result := verify(ctx, social.credential)

	switch result.Status {
	case google.Unavailable:
		s.Logger.Warn("social login unavailable", "reason", result.Reason)
		return 0, "", errUnavailable
	case google.Invalid:
		s.Logger.Info("invalid social credential", "reason", result.Reason)
		return 0, "", &httpError{http.StatusUnauthorized, "InvalidCredential", false}
	}

	return social.provider, result.Subject, nil
}

func (s *server) social(r *request) (any, error) {
	provider, subject, err := s.verifySocial(r.Context(), r.body)

	if err != nil {
		return nil, err
	}

	oldToken := cookieToken(r)
	var token string

	// 처음 보는 소셜 계정이면 새 계정을 만듦. 이 브라우저가 쓰던 로그인 토큰은 버리고 새로 줌
	result, err := s.inTx(r.Context(), func(tx pgx.Tx) (any, error) {
		if oldToken != "" {
			if err := accounts.RevokeToken(r.Context(), tx, oldToken); err != nil {
				return nil, err
			}
		}

		account, err := accounts.LoginSocial(r.Context(), tx, provider, subject)

		if err != nil {
			return nil, err
		}

		if err := accounts.DeleteExpiredTokens(r.Context(), tx, s.TokenLimits); err != nil {
			return nil, err
		}

		token, err = accounts.IssueToken(r.Context(), tx, account.UserID)
		return accountResponse{account}, err
	})

	if err != nil {
		return nil, err
	}

	s.setLoginCookie(r.w, token)
	return result, nil
}

func (s *server) link(r *request) (any, error) {
	token, err := requireCookie(r)

	if err != nil {
		return nil, err
	}

	provider, subject, err := s.verifySocial(r.Context(), r.body)

	if err != nil {
		return nil, err
	}

	// 게스트 계정이 소셜 계정으로 바뀜. 쿠키의 로그인 토큰은 그대로 씀
	result, err := s.inTx(r.Context(), func(tx pgx.Tx) (any, error) {
		account, found, err := accounts.FindByToken(r.Context(), tx, token, s.TokenLimits)

		if err != nil {
			return nil, err
		}

		if !found {
			return nil, errNotLoggedIn
		}

		outcome, err := accounts.ConvertGuest(r.Context(), tx, account.UserID, provider, subject)

		switch {
		case err != nil:
			return nil, err
		case outcome == accounts.NotGuest:
			return nil, &httpError{http.StatusConflict, "NotGuest", false}
		case outcome == accounts.InUse:
			return nil, &httpError{http.StatusConflict, "AccountInUse", false}
		}

		account.Provider = provider
		return accountResponse{account}, nil
	})

	if err != nil {
		return nil, err
	}

	s.Logger.Info("linked a social account", "userId", result.(accountResponse).Account.UserID)
	return result, nil
}

// parseService는 { service: "이름" }에서 이 서버가 입장권을 주는 서비스 이름을 꺼냄
func (s *server) parseService(body json.RawMessage) (string, error) {
	var fields struct {
		Service *string `json:"service"`
	}

	if err := json.Unmarshal(body, &fields); err != nil || fields.Service == nil {
		return "", errBadRequest
	}

	if !slices.Contains(s.Services, *fields.Service) {
		return "", errUnknownService
	}

	return *fields.Service, nil
}

func (s *server) ticket(r *request) (any, error) {
	token, err := requireCookie(r)

	if err != nil {
		return nil, err
	}

	service, err := s.parseService(r.body)

	if err != nil {
		return nil, err
	}

	if s.TicketSigner.IsZero() {
		return nil, errUnavailable
	}

	return s.inTx(r.Context(), func(tx pgx.Tx) (any, error) {
		account, found, err := accounts.FindByToken(r.Context(), tx, token, s.TokenLimits)

		if err != nil {
			return nil, err
		}

		if !found {
			return nil, errNotLoggedIn
		}

		if !s.AllowGuests && account.Provider == accounts.Guest {
			return nil, errGuestLoginDisabled
		}

		expiresAt := time.Now().Add(time.Duration(s.TicketLifetimeSeconds) * time.Second)
		issued, err := s.TicketSigner.Issue(int16(account.Provider), account.UserID, service, expiresAt)

		if err != nil {
			return nil, err
		}

		return struct {
			Ticket  string           `json:"ticket"`
			Account accounts.Account `json:"account"`
		}{issued, account}, nil
	})
}

func (s *server) logout(r *request) (any, error) {
	if token := cookieToken(r); token != "" {
		_, err := s.inTx(r.Context(), func(tx pgx.Tx) (any, error) {
			return nil, accounts.RevokeToken(r.Context(), tx, token)
		})

		if err != nil {
			return nil, err
		}
	}

	s.clearLoginCookie(r.w)
	return struct{}{}, nil
}
