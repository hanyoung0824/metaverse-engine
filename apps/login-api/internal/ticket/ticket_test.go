package ticket

import (
	"strings"
	"testing"
	"time"
)

// 게임 서버 테스트(apps/game-server/tests/TicketTests.cpp)도 같은 키와 골든 입장권을 확인함. 한쪽을 바꾸면 둘 다 바꿈
const (
	// 시드 바이트 0, 1, ..., 31
	goldenSigningKey = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8"
	goldenPublicKey  = "A6EHv_POEL4dcN0Y50vAmWfk1jCbpQ1fHdyGZBJVMbg"
	goldenTicket     = "AQEAAAAAB1vNFQAAAABw29iAAAECAwQFBgcICQoLDA0ODxBtYXJtYWxhZGUtc3RyZWV09Gq7mnuZDedQ-6ER8-y-D9zcVzA_PbugH8fQnPsvv7Bb6_43VWKV5CMEpPi6uT5tQ2EvQfVkpctaVa_fQrQTCw"
)

func goldenFields() Fields {
	fields := Fields{Provider: 1, AccountID: 123456789, ExpiresAt: time.Unix(1893456000, 0), Service: "marmalade-street"}

	for i := range fields.Nonce {
		fields.Nonce[i] = byte(i)
	}

	return fields
}

func TestGoldenTicket(t *testing.T) {
	signer, err := ParseSigningKey(goldenSigningKey)

	if err != nil {
		t.Fatal(err)
	}

	if signer.PublicKey() != goldenPublicKey {
		t.Fatalf("public key %s", signer.PublicKey())
	}

	ticket, err := signer.Encode(goldenFields())

	if err != nil {
		t.Fatal(err)
	}

	if ticket != goldenTicket {
		t.Fatalf("ticket %s", ticket)
	}

	fields, err := Decode(goldenPublicKey, ticket)

	if err != nil || fields != goldenFields() {
		t.Fatalf("decoded %+v, %v", fields, err)
	}
}

func TestIssueAndRejectTampering(t *testing.T) {
	signingKey, publicKey := GenerateKey()
	signer, err := ParseSigningKey(signingKey)

	if err != nil || signer.PublicKey() != publicKey {
		t.Fatalf("generated key: %v", err)
	}

	expires := time.Now().Add(time.Minute).Truncate(time.Second)
	first, _ := signer.Issue(0, 42, "game", expires)
	second, _ := signer.Issue(0, 42, "game", expires)

	if first == second {
		t.Fatal("two tickets share a nonce")
	}

	fields, err := Decode(publicKey, first)

	if err != nil || fields.AccountID != 42 || fields.Provider != 0 || fields.Service != "game" || !fields.ExpiresAt.Equal(expires) {
		t.Fatalf("decoded %+v, %v", fields, err)
	}

	// 한 글자만 바꿔도 서명이 맞지 않음
	tampered := []byte(first)
	tampered[5] ^= 1

	if _, err := Decode(publicKey, string(tampered)); err == nil {
		t.Fatal("tampered ticket accepted")
	}

	_, otherKey := GenerateKey()

	if _, err := Decode(otherKey, first); err == nil {
		t.Fatal("ticket accepted with another key")
	}

	for _, bad := range []string{"", "not-base64!", first[:len(first)-4]} {
		if _, err := Decode(publicKey, bad); err == nil {
			t.Fatalf("accepted %q", bad)
		}
	}
}

func TestServiceNamesAndKeys(t *testing.T) {
	for _, name := range []string{"a", "marmalade-street", "game2", strings.Repeat("a", 64)} {
		if !ValidService(name) {
			t.Errorf("%q should be valid", name)
		}
	}

	for _, name := range []string{"", "-game", "Game", "my_game", "게임", strings.Repeat("a", 65)} {
		if ValidService(name) {
			t.Errorf("%q should be invalid", name)
		}
	}

	signer, _ := ParseSigningKey(goldenSigningKey)

	if _, err := signer.Encode(Fields{Service: "Bad"}); err == nil {
		t.Error("encoded a ticket for an invalid service")
	}

	for _, key := range []string{"", "short", goldenPublicKey + "AA"} {
		if _, err := ParseSigningKey(key); err == nil {
			t.Errorf("accepted signing key %q", key)
		}
	}
}
