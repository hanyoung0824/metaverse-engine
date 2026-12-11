// 로그인 API를 실제 계정 DB(database/account.sql)로 확인함. METAVERSE_TEST_ACCOUNT_DATABASE_URL이 없으면 건너뜀
// 구글 검증은 가짜로 바꿔 끼움: "google:<sub>"는 그 sub로 통과, 그 밖에는 틀린 토큰
package api

import (
	"context"
	"encoding/json"
	"fmt"
	"math/rand/v2"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/jackc/pgx/v5/pgxpool"

	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/accounts"
	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/google"
	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/pgdb"
	"github.com/hanyoung0824/metaverse-engine/apps/login-api/internal/ticket"
)

var suffix = fmt.Sprintf("%d-%d", time.Now().UnixMilli(), rand.IntN(1_000_000))

func testPool(t *testing.T) *pgxpool.Pool {
	t.Helper()
	url := os.Getenv("METAVERSE_TEST_ACCOUNT_DATABASE_URL")

	if url == "" {
		t.Skip("METAVERSE_TEST_ACCOUNT_DATABASE_URL not set")
	}

	pool, err := pgdb.Connect(context.Background(), url, 4)

	if err != nil {
		t.Fatal(err)
	}

	t.Cleanup(pool.Close)
	return pool
}

func fakeGoogle(_ context.Context, credential string) google.Result {
	if sub, ok := strings.CutPrefix(credential, "google:"); ok {
		return google.Result{Status: google.Valid, Subject: "login-test-" + sub + "-" + suffix}
	}

	return google.Result{Status: google.Invalid, Reason: "test"}
}

// 입장권 서명 키. 테스트마다 새로 만듦
var testSigningKey, testPublicKey = ticket.GenerateKey()

const testService = "test-game"

// /auth/ticket 본문
var ticketBody = map[string]any{"service": testService}

func makeApp(pool *pgxpool.Pool, allowGuests bool, limits accounts.TokenLimits) http.Handler {
	signer, err := ticket.ParseSigningKey(testSigningKey)

	if err != nil {
		panic(err)
	}

	return New(Options{
		Pool:                  pool,
		Verifiers:             map[accounts.Provider]google.Verifier{accounts.Google: fakeGoogle},
		SecureCookie:          false,
		TicketSigner:          signer,
		TicketLifetimeSeconds: 60,
		Services:              []string{testService, "other-game"},
		TokenLimits:           limits,
		AllowGuests:           allowGuests,
	})
}

// 실제 서버와 같은 기간. 테스트가 개발 DB를 같이 쓸 수 있으므로, 더 짧게 하면 정리할 때 개발 중인 사람의 토큰까지 지움
var testLimits = accounts.DefaultTokenLimits

const day = 24 * time.Hour

// 브라우저처럼 쿠키 하나를 들고 다님
type browser struct {
	t     *testing.T
	app   http.Handler
	token string
}

type response struct {
	status    int
	body      map[string]any
	setCookie string
}

func (b *browser) send(method, url string, body any, contentType string) response {
	b.t.Helper()
	var payload string

	if method == http.MethodPost {
		if body == nil {
			body = map[string]any{}
		}

		bytes, _ := json.Marshal(body)
		payload = string(bytes)
	}

	request := httptest.NewRequest(method, url, strings.NewReader(payload))

	if method == http.MethodPost {
		request.Header.Set("Content-Type", contentType)
	}

	if b.token != "" {
		request.Header.Set("Cookie", "other=1; "+CookieName+"="+b.token)
	}

	recorder := httptest.NewRecorder()
	b.app.ServeHTTP(recorder, request)
	setCookie := recorder.Header().Get("Set-Cookie")

	if value, ok := strings.CutPrefix(setCookie, CookieName+"="); ok {
		b.token, _, _ = strings.Cut(value, ";")
	}

	var parsed map[string]any

	if err := json.Unmarshal(recorder.Body.Bytes(), &parsed); err != nil {
		b.t.Fatalf("%s %s: response is not a JSON object: %q", method, url, recorder.Body.String())
	}

	return response{recorder.Code, parsed, setCookie}
}

func (b *browser) get(url string) response { return b.send(http.MethodGet, url, nil, "") }
func (b *browser) post(url string, body any) response {
	return b.send(http.MethodPost, url, body, "application/json")
}

func account(r response) map[string]any {
	value, _ := r.body["account"].(map[string]any)
	return value
}

func social(credential string) map[string]any {
	return map[string]any{"provider": 1, "credential": credential}
}

func expectStatus(t *testing.T, r response, status int, code string) {
	t.Helper()

	if r.status != status || (code != "" && r.body["error"] != code) {
		t.Fatalf("got %d %v, want %d %s", r.status, r.body, status, code)
	}
}

// 게임 서버가 하는 확인(apps/game-server/src/Ticket.cpp). 서명이 맞으면 입장권의 값
func decodeTicket(t *testing.T, r response) ticket.Fields {
	t.Helper()
	text, _ := r.body["ticket"].(string)
	fields, err := ticket.Decode(testPublicKey, text)

	if err != nil {
		t.Fatalf("ticket %q: %v", text, err)
	}

	return fields
}

func TestRefusesRequestsBeforeLoginAndBadRequests(t *testing.T) {
	app := makeApp(testPool(t), true, testLimits)
	guest := &browser{t: t, app: app}
	expectStatus(t, guest.get("/auth/me"), 401, "NotLoggedIn")
	expectStatus(t, guest.post("/auth/ticket", nil), 401, "NotLoggedIn")
	expectStatus(t, guest.send("POST", "/auth/guest", nil, "text/plain"), 415, "JsonRequired")
	expectStatus(t, guest.get("/auth/nothing"), 404, "NotFound")
	expectStatus(t, guest.get("/auth/guest"), 404, "NotFound")
	expectStatus(t, guest.post("/auth/social", map[string]any{"provider": 0, "credential": "google:x"}), 400, "BadRequest")
	expectStatus(t, guest.post("/auth/social", map[string]any{"credential": "google:x"}), 400, "BadRequest")
	expectStatus(t, guest.post("/auth/social", map[string]any{"provider": 1, "credential": ""}), 400, "BadRequest")
	expectStatus(t, guest.post("/auth/social", map[string]any{"provider": 1.5, "credential": "google:x"}), 400, "BadRequest")
	expectStatus(t, guest.post("/auth/social", []int{1}), 400, "BadRequest")
	expectStatus(t, guest.send("POST", "/auth/guest", nil, "application/jsonp"), 415, "JsonRequired")
}

func TestGuestCookieAndOneTimeTickets(t *testing.T) {
	pool := testPool(t)
	guest := &browser{t: t, app: makeApp(pool, true, testLimits)}
	created := guest.post("/auth/guest", nil)
	expectStatus(t, created, 200, "")

	if account(created)["provider"] != float64(accounts.Guest) {
		t.Fatalf("provider: %v", created.body)
	}

	for _, want := range []string{"HttpOnly", "SameSite=Strict", "Path=/auth", "Max-Age=31536000"} {
		if !strings.Contains(created.setCookie, want) {
			t.Errorf("cookie %q has no %s", created.setCookie, want)
		}
	}

	if strings.Contains(created.setCookie, "Secure") {
		t.Errorf("cookie %q is Secure", created.setCookie)
	}

	userID, _ := account(created)["userId"].(string)

	if guest.token == "" || userID == "" {
		t.Fatalf("no token or userId: %v", created.body)
	}

	if got := account(guest.get("/auth/me"))["userId"]; got != userID {
		t.Fatalf("me: %v", got)
	}

	if _, ok := account(created)["nickname"]; ok {
		t.Fatalf("account has a nickname: %v", created.body)
	}

	// 입장권: 서명이 맞고, 이 계정과 서비스, 1분 뒤 만료. 받을 때마다 다름(nonce)
	ticketResponse := guest.post("/auth/ticket", ticketBody)
	expectStatus(t, ticketResponse, 200, "")

	if account(ticketResponse)["userId"] != userID {
		t.Fatalf("ticket account: %v", ticketResponse.body)
	}

	fields := decodeTicket(t, ticketResponse)
	untilExpiry := time.Until(fields.ExpiresAt)

	if fmt.Sprint(fields.AccountID) != userID || fields.Provider != int16(accounts.Guest) || fields.Service != testService ||
		untilExpiry < 58*time.Second || untilExpiry > 61*time.Second {
		t.Fatalf("ticket fields: %+v", fields)
	}

	another := decodeTicket(t, guest.post("/auth/ticket", map[string]any{"service": "other-game"}))

	if another.Service != "other-game" || another.Nonce == fields.Nonce {
		t.Fatalf("second ticket: %+v", another)
	}

	// 서비스는 이 서버가 아는 이름만
	expectStatus(t, guest.post("/auth/ticket", map[string]any{"service": "unknown-game"}), 400, "UnknownService")
	expectStatus(t, guest.post("/auth/ticket", nil), 400, "BadRequest")
	expectStatus(t, guest.post("/auth/ticket", map[string]any{"service": 3}), 400, "BadRequest")
}

func TestGoogleLoginLinkAndLogout(t *testing.T) {
	app := makeApp(testPool(t), true, testLimits)
	newBrowser := func() *browser { return &browser{t: t, app: app} }

	first := newBrowser().post("/auth/social", social("google:login"))
	expectStatus(t, first, 200, "")

	if account(first)["provider"] != float64(accounts.Google) {
		t.Fatalf("provider: %v", first.body)
	}

	if again := newBrowser().post("/auth/social", social("google:login")); account(again)["userId"] != account(first)["userId"] {
		t.Fatalf("second login made another account: %v", again.body)
	}

	expectStatus(t, newBrowser().post("/auth/social", social("wrong")), 401, "InvalidCredential")

	// 연동: 게스트 계정이 구글 계정으로 바뀌고 쿠키는 그대로 씀. 다시 하거나 남의 구글 계정이면 거절
	expectStatus(t, newBrowser().post("/auth/link", social("google:linked")), 401, "NotLoggedIn")
	guest := newBrowser()
	userID := account(guest.post("/auth/guest", nil))["userId"]
	linked := guest.post("/auth/link", social("google:linked"))

	if account(linked)["userId"] != userID || account(linked)["provider"] != float64(accounts.Google) {
		t.Fatalf("link: %v", linked.body)
	}

	if account(guest.get("/auth/me"))["provider"] != float64(accounts.Google) {
		t.Fatal("me after link is not Google")
	}

	expectStatus(t, guest.post("/auth/link", social("google:linked")), 409, "NotGuest")

	another := newBrowser()
	another.post("/auth/guest", nil)
	expectStatus(t, another.post("/auth/link", social("google:linked")), 409, "AccountInUse")

	if got := account(newBrowser().post("/auth/social", social("google:linked")))["userId"]; got != userID {
		t.Fatalf("Google login after link: %v, want %v", got, userID)
	}

	// 로그아웃하면 쿠키가 지워지고 그 토큰은 더는 쓸 수 없음
	oldToken := guest.token
	logout := guest.post("/auth/logout", nil)
	expectStatus(t, logout, 200, "")

	if !strings.Contains(logout.setCookie, "Max-Age=0") || !strings.Contains(logout.setCookie, "Expires=Thu, 01 Jan 1970") {
		t.Errorf("logout cookie: %q", logout.setCookie)
	}

	guest.token = oldToken
	expectStatus(t, guest.get("/auth/me"), 401, "NotLoggedIn")
}

func TestRefusesGuestsWhenGuestLoginIsOff(t *testing.T) {
	pool := testPool(t)
	app := makeApp(pool, true, testLimits)
	// 같은 DB를 보는, 게스트를 받지 않는 서버
	noGuestApp := makeApp(pool, false, testLimits)

	options := (&browser{t: t, app: app}).get("/auth/options").body

	if options["guest"] != true || options["google"] != true {
		t.Fatalf("options: %v", options)
	}

	options = (&browser{t: t, app: noGuestApp}).get("/auth/options").body

	if options["guest"] != false || options["google"] != true {
		t.Fatalf("options without guests: %v", options)
	}

	expectStatus(t, (&browser{t: t, app: noGuestApp}).post("/auth/guest", nil), 403, "GuestLoginDisabled")

	// 전에 만든 게스트 계정은 입장권을 받지 못하고, 구글과 연동하면 받음
	guest := &browser{t: t, app: app}
	guest.post("/auth/guest", nil)
	sameBrowser := &browser{t: t, app: noGuestApp, token: guest.token}
	expectStatus(t, sameBrowser.post("/auth/ticket", ticketBody), 403, "GuestLoginDisabled")
	expectStatus(t, sameBrowser.post("/auth/link", social("google:late-link")), 200, "")
	expectStatus(t, sameBrowser.post("/auth/ticket", ticketBody), 200, "")

	// 구글 로그인은 그대로 됨
	googleUser := &browser{t: t, app: noGuestApp}
	expectStatus(t, googleUser.post("/auth/social", social("google:no-guest")), 200, "")
	expectStatus(t, googleUser.post("/auth/ticket", ticketBody), 200, "")
}

// 로그인 토큰의 시각을 과거로 옮김
func ageToken(t *testing.T, pool *pgxpool.Pool, token string, createdAgo, usedAgo time.Duration) {
	t.Helper()
	_, err := pool.Exec(context.Background(),
		"UPDATE login_tokens SET created_at = now() - make_interval(secs => $2), last_used = now() - make_interval(secs => $3) "+
			"WHERE token_hash = $1",
		accounts.HashToken(token), createdAgo.Seconds(), usedAgo.Seconds())

	if err != nil {
		t.Fatal(err)
	}
}

func tokenExists(t *testing.T, pool *pgxpool.Pool, token string) bool {
	t.Helper()
	var exists bool

	if err := pool.QueryRow(context.Background(), "SELECT exists(SELECT 1 FROM login_tokens WHERE token_hash = $1)",
		accounts.HashToken(token)).Scan(&exists); err != nil {
		t.Fatal(err)
	}

	return exists
}

func TestLoginTokenExpiry(t *testing.T) {
	pool := testPool(t)
	app := makeApp(pool, true, testLimits) // 30일 안 쓰면, 만든 지 1년이 지나면 끝남
	login := func() *browser {
		b := &browser{t: t, app: app}
		expectStatus(t, b.post("/auth/guest", nil), 200, "")
		return b
	}

	// 기간 안이면 쓸 때마다 마지막 사용 시각이 갱신되어 계속 쓸 수 있음
	active := login()
	ageToken(t, pool, active.token, 360*day, 29*day)
	expectStatus(t, active.get("/auth/me"), 200, "")
	ageToken(t, pool, active.token, 364*day, 0)
	expectStatus(t, active.post("/auth/ticket", ticketBody), 200, "")

	// 오래 쓰지 않음: 401이고 쿠키를 지움
	idle := login()
	ageToken(t, pool, idle.token, 31*day, 31*day)
	me := idle.get("/auth/me")
	expectStatus(t, me, 401, "NotLoggedIn")

	if !strings.Contains(me.setCookie, "Max-Age=0") {
		t.Errorf("expired token did not clear the cookie: %q", me.setCookie)
	}

	// 계속 썼어도 만든 지 오래됨
	old := login()
	ageToken(t, pool, old.token, 366*day, time.Hour)
	expectStatus(t, old.post("/auth/ticket", ticketBody), 401, "NotLoggedIn")
	expectStatus(t, old.post("/auth/link", social("google:expired-link")), 401, "NotLoggedIn")

	// 기간이 지난 토큰은 소셜 로그인으로 토큰을 줄 때, 게스트를 만들 때 DB에서 지움
	staleIdle, staleOld := login(), login()
	ageToken(t, pool, staleIdle.token, 40*day, 40*day)
	ageToken(t, pool, staleOld.token, 400*day, 0)
	expectStatus(t, (&browser{t: t, app: app}).post("/auth/social", social("google:cleanup")), 200, "")

	if tokenExists(t, pool, staleIdle.token) || tokenExists(t, pool, staleOld.token) {
		t.Error("social login did not delete the expired tokens")
	}

	later := login()
	ageToken(t, pool, later.token, 31*day, 31*day)
	login()

	if tokenExists(t, pool, later.token) {
		t.Error("guest login did not delete the expired token")
	}

	if !tokenExists(t, pool, active.token) {
		t.Error("cleanup deleted a token that is still valid")
	}
}
