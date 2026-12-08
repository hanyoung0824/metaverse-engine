# 로그인 서버 이미지. 빌드 컨텍스트는 이 폴더(login/)
#   docker build -t metaverse-login login
# 실행: 설정 파일을 /app/config/login-config.jsonc에 넣고, 계정 DB는 환경 변수 ACCOUNT_DATABASE_URL로 넘김
#   컨테이너 안에서는 설정의 listen.address를 0.0.0.0으로 둠

FROM node:26.14.0-slim

WORKDIR /app
COPY package.json package-lock.json ./
RUN npm ci --omit=dev && npm cache clean --force
COPY tsconfig.json ./
COPY src ./src

ENV NODE_ENV=production
USER node
EXPOSE 8080
CMD ["node", "src/main.ts", "/app/config/login-config.jsonc"]
