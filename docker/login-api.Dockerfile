# 로그인 API 서버 이미지 (Go). 빌드 컨텍스트는 apps/login-api/ 폴더 (빌드에서 뺄 것은 옆의 login-api.Dockerfile.dockerignore)
#   docker build -f docker/login-api.Dockerfile -t metaverse-login-api apps/login-api
# 실행: 설정 파일을 /app/config/login-api-config.jsonc에 넣고, 계정 DB는 환경 변수 ACCOUNT_DATABASE_URL,
#   입장권 서명 키는 TICKET_SIGNING_KEY로 넘김
# 입장권 키 만들기: docker run --rm metaverse-login-api keygen
#   컨테이너 안에서는 설정의 listen.address를 0.0.0.0으로 둠

FROM golang:1.27.5 AS build

WORKDIR /src
# 의존성만 먼저 받아 두면 소스만 바뀌었을 때 이 단계를 다시 하지 않음
COPY go.mod go.sum ./
RUN go mod download
COPY . .
RUN CGO_ENABLED=0 go build -trimpath -ldflags="-s -w" -o /out/login-api .

# 실행 파일 하나와 CA 인증서(구글 공개 키를 HTTPS로 받음)만 있는 작은 이미지. nonroot 사용자로 실행
FROM gcr.io/distroless/static-debian12:nonroot

COPY --from=build /out/login-api /app/login-api
EXPOSE 8080
ENTRYPOINT ["/app/login-api"]
CMD ["/app/config/login-api-config.jsonc"]
