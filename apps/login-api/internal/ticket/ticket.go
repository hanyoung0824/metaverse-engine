// Package ticket은 게임 서버 입장권. 로그인 API 서버가 Ed25519 개인 키로 서명하고, 게임 서버는 공개 키로 확인만 함
// 게임 서버는 계정 DB에 닿지 않고도 입장권이 진짜인지, 어느 계정과 서비스용인지, 기한 안인지 알 수 있음
// 한 번만 쓰게 하는 것은 게임 서버가 쓴 입장권의 nonce를 서비스 DB(used_tickets)에 남겨서 막음
//
// 형식 (모든 정수는 빅 엔디언). 이 바이트 전체를 base64url(패딩 없음)로 보냄
//
//	0    1   형식 버전 (1)
//	1    1   로그인 방식 (accounts.Provider)
//	2    8   계정 id (account_id)
//	10   8   만료 시각 (유닉스 초)
//	18   16  nonce (무작위)
//	34   1   서비스 이름 길이 N
//	35   N   서비스 이름 (ValidService)
//	35+N 64  Ed25519 서명 (0부터 35+N까지의 바이트에 대해)
//
// 게임 서버(C++)의 apps/game-server/src/Ticket.cpp와 같아야 함. 두 쪽 테스트가 같은 골든 입장권을 확인함
package ticket

import (
	"crypto/ed25519"
	"crypto/rand"
	"encoding/base64"
	"encoding/binary"
	"errors"
	"fmt"
	"regexp"
	"time"
)

const (
	version    = 1
	nonceSize  = 16
	headerSize = 35
)

// MaxLifetime은 입장권을 쓸 수 있는 가장 긴 시간. 게임 서버는 이보다 먼 만료 시각을 받지 않음
const MaxLifetime = 10 * time.Minute

var servicePattern = regexp.MustCompile(`^[a-z0-9][a-z0-9-]{0,63}$`)

// ValidService는 서비스 이름 규칙: 소문자, 숫자, -(맨 앞 제외), 1~64자. 예: marmalade-street
func ValidService(name string) bool {
	return servicePattern.MatchString(name)
}

// Fields는 입장권에 담는 값
type Fields struct {
	Provider  int16
	AccountID int64
	ExpiresAt time.Time
	Nonce     [nonceSize]byte
	Service   string
}

// Signer는 입장권을 서명함
type Signer struct {
	key ed25519.PrivateKey
}

var encoding = base64.RawURLEncoding

// ParseSigningKey는 TICKET_SIGNING_KEY 값(Ed25519 시드 32바이트, base64url)으로 Signer를 만듦
func ParseSigningKey(text string) (Signer, error) {
	seed, err := encoding.DecodeString(text)

	if err != nil || len(seed) != ed25519.SeedSize {
		return Signer{}, errors.New("ticket signing key must be 32 bytes in base64url (generate one with: login-api keygen)")
	}

	return Signer{ed25519.NewKeyFromSeed(seed)}, nil
}

// GenerateKey는 새 키 한 쌍. 서명 키(로그인 API 서버의 TICKET_SIGNING_KEY)와 공개 키(게임 서버의 TICKET_PUBLIC_KEYS)
func GenerateKey() (signingKey, publicKey string) {
	seed := make([]byte, ed25519.SeedSize)
	_, _ = rand.Read(seed) // crypto/rand.Read는 실패하지 않음
	signer := Signer{ed25519.NewKeyFromSeed(seed)}
	return encoding.EncodeToString(seed), signer.PublicKey()
}

// IsZero는 서명 키가 없는지 알려 줌
func (s Signer) IsZero() bool {
	return s.key == nil
}

// PublicKey는 게임 서버 설정에 넣을 공개 키(base64url)
func (s Signer) PublicKey() string {
	return encoding.EncodeToString(s.key.Public().(ed25519.PublicKey))
}

// Issue는 무작위 nonce로 새 입장권을 만듦
func (s Signer) Issue(provider int16, accountID int64, service string, expiresAt time.Time) (string, error) {
	fields := Fields{Provider: provider, AccountID: accountID, ExpiresAt: expiresAt, Service: service}
	_, _ = rand.Read(fields.Nonce[:])
	return s.Encode(fields)
}

// Encode는 정해진 값으로 입장권을 만듦. Ed25519 서명은 늘 같으므로 테스트에서 골든 값과 비교할 수 있음
func (s Signer) Encode(fields Fields) (string, error) {
	if !ValidService(fields.Service) {
		return "", fmt.Errorf("invalid service name %q", fields.Service)
	}

	if fields.Provider < 0 || fields.Provider > 0xFF {
		return "", fmt.Errorf("provider %d does not fit in a byte", fields.Provider)
	}

	data := make([]byte, headerSize, headerSize+len(fields.Service)+ed25519.SignatureSize)
	data[0] = version
	data[1] = byte(fields.Provider)
	binary.BigEndian.PutUint64(data[2:], uint64(fields.AccountID))
	binary.BigEndian.PutUint64(data[10:], uint64(fields.ExpiresAt.Unix()))
	copy(data[18:], fields.Nonce[:])
	data[34] = byte(len(fields.Service))
	data = append(data, fields.Service...)
	data = append(data, ed25519.Sign(s.key, data)...)
	return encoding.EncodeToString(data), nil
}

// Decode는 입장권을 공개 키로 확인하고 값을 꺼냄. 기한과 서비스는 확인하지 않음(게임 서버가 함). 테스트에서 씀
func Decode(publicKey, text string) (Fields, error) {
	key, err := encoding.DecodeString(publicKey)

	if err != nil || len(key) != ed25519.PublicKeySize {
		return Fields{}, errors.New("bad public key")
	}

	data, err := encoding.DecodeString(text)

	if err != nil || len(data) < headerSize+ed25519.SignatureSize || data[0] != version {
		return Fields{}, errors.New("malformed ticket")
	}

	signedSize := headerSize + int(data[34])

	if data[34] == 0 || len(data) != signedSize+ed25519.SignatureSize {
		return Fields{}, errors.New("malformed ticket")
	}

	if !ed25519.Verify(key, data[:signedSize], data[signedSize:]) {
		return Fields{}, errors.New("bad signature")
	}

	fields := Fields{
		Provider:  int16(data[1]),
		AccountID: int64(binary.BigEndian.Uint64(data[2:])),
		ExpiresAt: time.Unix(int64(binary.BigEndian.Uint64(data[10:])), 0),
		Service:   string(data[headerSize:signedSize]),
	}
	copy(fields.Nonce[:], data[18:34])
	return fields, nil
}
