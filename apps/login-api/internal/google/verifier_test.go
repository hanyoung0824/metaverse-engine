package google

import (
	"context"
	"crypto"
	"crypto/rand"
	"crypto/rsa"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"math/big"
	"net/http"
	"net/http/httptest"
	"sync/atomic"
	"testing"
	"time"
)

const clientID = "test-client.apps.googleusercontent.com"

func signToken(t *testing.T, key *rsa.PrivateKey, kid string, claims map[string]any) string {
	t.Helper()
	encode := func(value any) string {
		bytes, err := json.Marshal(value)

		if err != nil {
			t.Fatal(err)
		}

		return base64.RawURLEncoding.EncodeToString(bytes)
	}
	signed := encode(map[string]string{"alg": "RS256", "kid": kid, "typ": "JWT"}) + "." + encode(claims)
	digest := sha256.Sum256([]byte(signed))
	signature, err := rsa.SignPKCS1v15(rand.Reader, key, crypto.SHA256, digest[:])

	if err != nil {
		t.Fatal(err)
	}

	return signed + "." + base64.RawURLEncoding.EncodeToString(signature)
}

func TestVerifier(t *testing.T) {
	key, err := rsa.GenerateKey(rand.Reader, 2048)

	if err != nil {
		t.Fatal(err)
	}

	var fetches atomic.Int32
	certs := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		fetches.Add(1)
		w.Header().Set("Cache-Control", "public, max-age=3600")
		_ = json.NewEncoder(w).Encode(map[string]any{"keys": []map[string]string{{
			"kid": "k1",
			"kty": "RSA",
			"alg": "RS256",
			"n":   base64.RawURLEncoding.EncodeToString(key.N.Bytes()),
			"e":   base64.RawURLEncoding.EncodeToString(big.NewInt(int64(key.E)).Bytes()),
		}}})
	}))
	defer certs.Close()

	now := time.Unix(1_800_000_000, 0)
	verify := NewVerifier(clientID, Options{CertsURL: certs.URL, Now: func() time.Time { return now }})
	claims := func(changes map[string]any) map[string]any {
		base := map[string]any{
			"iss": "https://accounts.google.com",
			"aud": clientID,
			"sub": "1234567890",
			"iat": now.Unix() - 10,
			"exp": now.Unix() + 3600,
		}

		for name, value := range changes {
			if value == nil {
				delete(base, name)
			} else {
				base[name] = value
			}
		}

		return base
	}

	ctx := context.Background()
	good := verify(ctx, signToken(t, key, "k1", claims(nil)))

	if good.Status != Valid || good.Subject != "1234567890" {
		t.Fatalf("valid token refused: %+v", good)
	}

	other, _ := rsa.GenerateKey(rand.Reader, 2048)
	invalid := map[string]string{
		"wrong audience":  signToken(t, key, "k1", claims(map[string]any{"aud": "someone-else"})),
		"wrong issuer":    signToken(t, key, "k1", claims(map[string]any{"iss": "https://evil.example"})),
		"expired":         signToken(t, key, "k1", claims(map[string]any{"exp": now.Unix() - 400})),
		"no sub":          signToken(t, key, "k1", claims(map[string]any{"sub": nil})),
		"unknown kid":     signToken(t, key, "k2", claims(nil)),
		"other signature": signToken(t, other, "k1", claims(nil)),
		"not a jwt":       "hello",
	}

	for name, token := range invalid {
		if result := verify(ctx, token); result.Status != Invalid {
			t.Errorf("%s: got %+v", name, result)
		}
	}

	// 시계가 조금 어긋난 것은 받음, aud가 배열이어도 받음
	if result := verify(ctx, signToken(t, key, "k1", claims(map[string]any{"exp": now.Unix() - 100, "aud": []string{"x", clientID}}))); result.Status != Valid {
		t.Errorf("skew/array aud refused: %+v", result)
	}

	if fetches.Load() != 1 {
		t.Errorf("certs fetched %d times, want 1 (cached)", fetches.Load())
	}

	// 공개 키를 받지 못하면 Unavailable
	certs.Close()
	down := NewVerifier(clientID, Options{CertsURL: certs.URL, Now: func() time.Time { return now }})

	if result := down(ctx, signToken(t, key, "k1", claims(nil))); result.Status != Unavailable {
		t.Errorf("certs down: got %+v", result)
	}
}
