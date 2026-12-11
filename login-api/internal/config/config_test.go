package config

import "testing"

func TestParseJsonc(t *testing.T) {
	type sample struct {
		URL  string `json:"url"`
		Port int    `json:"port"`
	}

	var got sample
	text := []byte(`// 맨 위 주석
{
	/* 여러 줄
	   주석 */
	"url": "http://a//b", // 문자열 안의 //는 그대로
	"port": 8080
}`)

	if err := Parse(text, []string{"url", "port"}, &got); err != nil {
		t.Fatal(err)
	}

	if got.URL != "http://a//b" || got.Port != 8080 {
		t.Fatalf("got %+v", got)
	}

	if err := Parse([]byte(`{"prot": 1}`), []string{"port"}, &got); err == nil || err.Error() != `unknown key "prot"` {
		t.Fatalf("unknown key not reported: %v", err)
	}

	if err := Parse([]byte(`[1]`), nil, &got); err == nil {
		t.Fatal("array accepted")
	}
}
