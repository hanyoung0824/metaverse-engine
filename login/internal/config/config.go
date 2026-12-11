// Package config는 JSONC 설정 파일을 읽음. 로그인 API 서버에 묶이지 않은 부품이라 나중에 다른 Go 서비스와 같이 쓸 곳으로 옮길 수 있음
package config

import (
	"bytes"
	"encoding/json"
	"fmt"
	"os"
	"regexp"
	"slices"
	"strings"
)

// 문자열, // 주석, /* */ 주석. 문자열 안의 //는 남기려고 문자열도 같이 찾음
var jsoncToken = regexp.MustCompile(`("(?:\\.|[^"\\])*")|//[^\n]*|/\*[\s\S]*?\*/`)

// StripComments는 JSONC의 주석을 지워 JSON으로 만듦
func StripComments(text []byte) []byte {
	return jsoncToken.ReplaceAllFunc(text, func(match []byte) []byte {
		if match[0] == '"' {
			return match
		}

		return nil
	})
}

// Load는 path의 JSONC를 out(구조체 포인터)으로 읽음
// 맨 위 단계에 knownKeys에 없는 키가 있으면 오타로 보고 에러를 돌려줌
func Load(path string, knownKeys []string, out any) error {
	text, err := os.ReadFile(path)

	if err != nil {
		return err
	}

	return Parse(text, knownKeys, out)
}

// Parse는 Load와 같고 파일 대신 내용을 받음
func Parse(text []byte, knownKeys []string, out any) error {
	text = StripComments(text)
	var top map[string]json.RawMessage

	if err := json.Unmarshal(text, &top); err != nil || top == nil {
		return fmt.Errorf("must be an object")
	}

	for key := range top {
		if !slices.Contains(knownKeys, key) {
			return fmt.Errorf("unknown key %q", key)
		}
	}

	decoder := json.NewDecoder(bytes.NewReader(text))

	if err := decoder.Decode(out); err != nil {
		return err
	}

	return nil
}

// Env는 환경 변수 name이 비어 있지 않으면 그 값, 아니면 fallback
func Env(name, fallback string) string {
	if value := strings.TrimSpace(os.Getenv(name)); value != "" {
		return value
	}

	return fallback
}
