// Package google은 구글 ID 토큰(JWT) 검증. 서명(구글 공개 키, RS256), 발급자, 대상(client ID), 만료를 확인함
// 공개 키는 구글의 JWKS 주소에서 받아 응답의 Cache-Control max-age 동안 캐시함
package google

import (
	"context"
	"crypto"
	"crypto/rsa"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"math/big"
	"net/http"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"time"
)

// CertsURL은 구글이 ID 토큰 서명 공개 키를 두는 곳
const CertsURL = "https://www.googleapis.com/oauth2/v3/certs"

// Status는 검증 결과의 종류
type Status int

const (
	Valid Status = iota
	Invalid
	// 공개 키를 받지 못함
	Unavailable
)

// Result는 검증 결과. Valid면 Subject가 그 방식의 사용자 id(sub), 아니면 Reason에 까닭
type Result struct {
	Status  Status
	Subject string
	Reason  string
}

// Verifier는 소셜 로그인 자격 증명 검증기
type Verifier func(ctx context.Context, credential string) Result

const (
	// 서버 시계와 구글 시계가 어긋날 수 있는 만큼
	clockSkew = 300 * time.Second
	// 만료가 이보다 멀면 받지 않음
	maxExpiry = 24 * time.Hour
	// 응답에 max-age가 없을 때 공개 키를 다시 받기까지
	defaultCacheTime = time.Hour
)

var issuers = []string{"accounts.google.com", "https://accounts.google.com"}

// Options는 시험용으로 바꿀 수 있는 것
type Options struct {
	CertsURL string
	Client   *http.Client
	Now      func() time.Time
}

type keyCache struct {
	mu      sync.Mutex
	keys    map[string]*rsa.PublicKey
	expires time.Time
}

// NewVerifier는 대상(aud)이 clientID인 구글 ID 토큰을 받는 검증기
func NewVerifier(clientID string, options Options) Verifier {
	if options.CertsURL == "" {
		options.CertsURL = CertsURL
	}

	if options.Client == nil {
		options.Client = &http.Client{Timeout: 10 * time.Second}
	}

	if options.Now == nil {
		options.Now = time.Now
	}

	cache := &keyCache{}

	return func(ctx context.Context, idToken string) Result {
		// 키를 받지 못한 것과 토큰이 틀린 것을 나눔
		keys, err := cache.get(ctx, options)

		if err != nil {
			return Result{Status: Unavailable, Reason: err.Error()}
		}

		subject, err := verify(idToken, clientID, keys, options.Now())

		if err != nil {
			return Result{Status: Invalid, Reason: err.Error()}
		}

		return Result{Status: Valid, Subject: subject}
	}
}

func (c *keyCache) get(ctx context.Context, options Options) (map[string]*rsa.PublicKey, error) {
	c.mu.Lock()
	defer c.mu.Unlock()

	if c.keys != nil && options.Now().Before(c.expires) {
		return c.keys, nil
	}

	keys, maxAge, err := fetchKeys(ctx, options)

	if err != nil {
		return nil, err
	}

	c.keys = keys
	c.expires = options.Now().Add(maxAge)
	return keys, nil
}

var maxAgePattern = regexp.MustCompile(`max-age=(\d+)`)

func fetchKeys(ctx context.Context, options Options) (map[string]*rsa.PublicKey, time.Duration, error) {
	request, err := http.NewRequestWithContext(ctx, http.MethodGet, options.CertsURL, nil)

	if err != nil {
		return nil, 0, err
	}

	response, err := options.Client.Do(request)

	if err != nil {
		return nil, 0, fmt.Errorf("fetching Google certs: %w", err)
	}

	defer response.Body.Close()

	if response.StatusCode != http.StatusOK {
		return nil, 0, fmt.Errorf("fetching Google certs: HTTP %d", response.StatusCode)
	}

	var body struct {
		Keys []struct {
			Kid string `json:"kid"`
			Kty string `json:"kty"`
			N   string `json:"n"`
			E   string `json:"e"`
		} `json:"keys"`
	}

	if err := json.NewDecoder(response.Body).Decode(&body); err != nil {
		return nil, 0, fmt.Errorf("reading Google certs: %w", err)
	}

	keys := make(map[string]*rsa.PublicKey)

	for _, key := range body.Keys {
		if key.Kty != "RSA" {
			continue
		}

		n, errN := base64.RawURLEncoding.DecodeString(key.N)
		e, errE := base64.RawURLEncoding.DecodeString(key.E)

		if errN != nil || errE != nil || len(e) == 0 || len(e) > 4 {
			continue
		}

		keys[key.Kid] = &rsa.PublicKey{N: new(big.Int).SetBytes(n), E: int(new(big.Int).SetBytes(e).Int64())}
	}

	if len(keys) == 0 {
		return nil, 0, errors.New("no usable Google certs")
	}

	maxAge := defaultCacheTime

	if match := maxAgePattern.FindStringSubmatch(response.Header.Get("Cache-Control")); match != nil {
		if seconds, err := strconv.Atoi(match[1]); err == nil {
			maxAge = time.Duration(seconds) * time.Second
		}
	}

	return keys, maxAge, nil
}

// verify는 ID 토큰을 확인하고 sub를 돌려줌
func verify(idToken, audience string, keys map[string]*rsa.PublicKey, now time.Time) (string, error) {
	parts := strings.Split(idToken, ".")

	if len(parts) != 3 {
		return "", errors.New("wrong number of segments in token")
	}

	var header struct {
		Alg string `json:"alg"`
		Kid string `json:"kid"`
	}

	if err := decodeSegment(parts[0], &header); err != nil {
		return "", fmt.Errorf("bad header: %w", err)
	}

	if header.Alg != "RS256" {
		return "", fmt.Errorf("unsupported algorithm %q", header.Alg)
	}

	key := keys[header.Kid]

	if key == nil {
		return "", fmt.Errorf("no key for kid %q", header.Kid)
	}

	signature, err := base64.RawURLEncoding.DecodeString(parts[2])

	if err != nil {
		return "", errors.New("bad signature encoding")
	}

	digest := sha256.Sum256([]byte(parts[0] + "." + parts[1]))

	if err := rsa.VerifyPKCS1v15(key, crypto.SHA256, digest[:], signature); err != nil {
		return "", errors.New("invalid token signature")
	}

	var claims struct {
		Iss string          `json:"iss"`
		Aud json.RawMessage `json:"aud"`
		Sub string          `json:"sub"`
		Iat *float64        `json:"iat"`
		Exp *float64        `json:"exp"`
	}

	if err := decodeSegment(parts[1], &claims); err != nil {
		return "", fmt.Errorf("bad payload: %w", err)
	}

	if claims.Iat == nil {
		return "", errors.New("no issue time in token")
	}

	if claims.Exp == nil {
		return "", errors.New("no expiration time in token")
	}

	iat := time.Unix(int64(*claims.Iat), 0)
	exp := time.Unix(int64(*claims.Exp), 0)

	if !exp.Before(now.Add(maxExpiry)) {
		return "", errors.New("expiration time too far in future")
	}

	if now.Before(iat.Add(-clockSkew)) {
		return "", errors.New("token used too early")
	}

	if now.After(exp.Add(clockSkew)) {
		return "", errors.New("token used too late")
	}

	if !containsString(issuers, claims.Iss) {
		return "", fmt.Errorf("invalid issuer %q", claims.Iss)
	}

	if !audienceMatches(claims.Aud, audience) {
		return "", errors.New("wrong recipient")
	}

	if claims.Sub == "" {
		return "", errors.New("no sub")
	}

	return claims.Sub, nil
}

func decodeSegment(segment string, out any) error {
	bytes, err := base64.RawURLEncoding.DecodeString(strings.TrimRight(segment, "="))

	if err != nil {
		return err
	}

	return json.Unmarshal(bytes, out)
}

// aud는 문자열 하나이거나 문자열 배열
func audienceMatches(raw json.RawMessage, audience string) bool {
	var one string

	if json.Unmarshal(raw, &one) == nil {
		return one == audience
	}

	var many []string
	return json.Unmarshal(raw, &many) == nil && containsString(many, audience)
}

func containsString(list []string, value string) bool {
	for _, item := range list {
		if item == value {
			return true
		}
	}

	return false
}
