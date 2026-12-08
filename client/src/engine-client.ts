// 엔진 서버에 붙는 클라이언트. 연결과 로그인, 닉네임을 맡고, 콘텐츠 패킷은 on()과 send()로 주고받음
//
//   const client = new EngineClient({ url: 'ws://127.0.0.1:12345', contentProtocolVersion: 1 });
//   client.on(Said, (packet) => ...);         // 콘텐츠 패킷 핸들러는 connect() 전에 등록
//   await client.connect();
//   const login = await client.loginAsGuest(savedToken);
//   if (login.guestToken) save(login.guestToken);
//   if (!login.nickname) await client.setNickname('봉봉곰');
//   // onEntered가 불리면 콘텐츠 패킷을 보낼 수 있음

import { Connection, type ConnectionOptions, type DisconnectInfo } from './connection.js';
import {
    GoogleLogin,
    GuestLogin,
    isValidNickname,
    LinkGoogle,
    LinkGoogleResult,
    LinkGoogleResultPacket,
    LoginResult,
    LoginResultPacket,
    makeProtocolVersion,
    maxGoogleIdTokenBytes,
    maxGuestTokenBytes,
    SetNickname,
    SetNicknameResult,
    SetNicknameResultPacket,
} from './engine-protocol.js';
import type { PacketType } from './packet.js';

export interface EngineClientOptions extends Omit<ConnectionOptions, 'protocolVersion'> {
    // 카트리지의 프로토콜 버전(0~255). 서버 카트리지의 getProtocolVersion()과 같아야 접속됨
    contentProtocolVersion: number;
}

export interface EnteredUser {
    userId: bigint;
    nickname: string;
}

// 응답을 기다리는 요청. 서버는 요청 순서대로 답하므로 종류마다 줄을 세움
class PendingQueue<T> {
    private readonly waiting: { resolve: (value: T) => void; reject: (error: Error) => void }[] = [];

    add(): Promise<T> {
        return new Promise((resolve, reject) => this.waiting.push({ resolve, reject }));
    }

    resolve(value: T): boolean {
        const next = this.waiting.shift();
        next?.resolve(value);
        return next !== undefined;
    }

    rejectAll(error: Error): void {
        for (const next of this.waiting.splice(0)) {
            next.reject(error);
        }
    }
}

const encoder = new TextEncoder();

export class EngineClient {
    // 다시 접속할 때마다 불림. 세션이 없으면 여기서 다시 로그인하면 됨
    onConnected?: () => void;
    onDisconnected?: (info: DisconnectInfo) => void;
    // 닉네임까지 정해져 입장함. 콘텐츠 패킷을 주고받을 수 있음
    onEntered?: (user: EnteredUser) => void;
    // 세션이 끝나 로그인 상태가 풀림(재접속했지만 세션이 없거나, 다시 접속하지 않는 끊김)
    onLoggedOut?: () => void;

    readonly connection: Connection;

    private userIdValue: bigint | null = null;
    private nicknameValue = '';

    private readonly logins = new PendingQueue<LoginResultPacket>();
    private readonly links = new PendingQueue<LinkGoogleResult>();
    private readonly nicknames = new PendingQueue<SetNicknameResultPacket>();

    constructor(options: EngineClientOptions) {
        this.connection = new Connection({ ...options, protocolVersion: makeProtocolVersion(options.contentProtocolVersion) });

        this.connection.on(LoginResultPacket, (packet) => this.handleLoginResult(packet));
        this.connection.on(LinkGoogleResultPacket, (packet) => this.links.resolve(packet.result));
        this.connection.on(SetNicknameResultPacket, (packet) => this.handleSetNicknameResult(packet));

        this.connection.onConnected = () => this.onConnected?.();
        this.connection.onDisconnected = (info) => {
            this.rejectPending(new Error('disconnected'));

            if (!info.willReconnect) {
                this.clearUser();
            }

            this.onDisconnected?.(info);
        };
        this.connection.onSessionLost = () => this.clearUser();
    }

    // 로그인한 사용자. 로그인 전이면 null
    get userId(): bigint | null {
        return this.userIdValue;
    }

    // 정해 둔 닉네임. 없으면 빈 문자열
    get nickname(): string {
        return this.nicknameValue;
    }

    get isEntered(): boolean {
        return this.userIdValue !== null && this.nicknameValue !== '';
    }

    // 콘텐츠 패킷 핸들러. connect() 전에 등록
    on<T>(type: PacketType<T>, handler: (packet: T) => void): void {
        this.connection.on(type, handler);
    }

    send<T>(type: PacketType<T>, value: T): void {
        this.connection.send(type, value);
    }

    connect(): Promise<void> {
        return this.connection.connect();
    }

    close(): void {
        this.connection.close();
    }

    // 처음이면 guestToken 없이 부르고, 결과의 guestToken을 보관해 두었다가 다음에 넘김
    loginAsGuest(guestToken = ''): Promise<LoginResultPacket> {
        if (encoder.encode(guestToken).length > maxGuestTokenBytes) {
            return Promise.resolve(failedLogin(LoginResult.InvalidToken));
        }

        return this.request(this.logins, () => this.connection.send(GuestLogin, { guestToken }));
    }

    // idToken은 구글 로그인으로 받은 ID 토큰(JWT)
    loginWithGoogle(idToken: string): Promise<LoginResultPacket> {
        if (!isGoogleIdTokenSize(idToken)) {
            return Promise.resolve(failedLogin(LoginResult.InvalidToken));
        }

        return this.request(this.logins, () => this.connection.send(GoogleLogin, { idToken }));
    }

    // 게스트 계정을 구글 계정으로 바꿈. Ok면 그 뒤로는 구글 로그인으로 같은 계정에 들어오고, 보관한 게스트 토큰은 버려도 됨
    linkGoogle(idToken: string): Promise<LinkGoogleResult> {
        if (!isGoogleIdTokenSize(idToken)) {
            return Promise.resolve(LinkGoogleResult.InvalidToken);
        }

        return this.request(this.links, () => this.connection.send(LinkGoogle, { idToken }));
    }

    // 규칙에 맞지 않으면 보내지 않고 InvalidNickname
    setNickname(nickname: string): Promise<SetNicknameResultPacket> {
        if (!isValidNickname(nickname)) {
            return Promise.resolve({ result: SetNicknameResult.InvalidNickname, nickname: '' });
        }

        return this.request(this.nicknames, () => this.connection.send(SetNickname, { nickname }));
    }

    private request<T>(queue: PendingQueue<T>, send: () => void): Promise<T> {
        if (!this.connection.isConnected) {
            return Promise.reject(new Error('not connected'));
        }

        const response = queue.add();
        send();
        return response;
    }

    private handleLoginResult(packet: LoginResultPacket): void {
        this.logins.resolve(packet);

        if (packet.result !== LoginResult.Ok) {
            return;
        }

        this.userIdValue = packet.userId;
        this.nicknameValue = packet.nickname;

        if (packet.nickname) {
            this.onEntered?.({ userId: packet.userId, nickname: packet.nickname });
        }
    }

    private handleSetNicknameResult(packet: SetNicknameResultPacket): void {
        this.nicknames.resolve(packet);

        if (packet.result === SetNicknameResult.Ok && this.userIdValue !== null) {
            this.nicknameValue = packet.nickname;
            this.onEntered?.({ userId: this.userIdValue, nickname: packet.nickname });
        }
    }

    private rejectPending(error: Error): void {
        this.logins.rejectAll(error);
        this.links.rejectAll(error);
        this.nicknames.rejectAll(error);
    }

    private clearUser(): void {
        const wasLoggedIn = this.userIdValue !== null;
        this.userIdValue = null;
        this.nicknameValue = '';

        if (wasLoggedIn) {
            this.onLoggedOut?.();
        }
    }
}

function failedLogin(result: LoginResult): LoginResultPacket {
    return { result, userId: 0n, nickname: '', guestToken: '' };
}

function isGoogleIdTokenSize(idToken: string): boolean {
    const size = encoder.encode(idToken).length;
    return size > 0 && size <= maxGoogleIdTokenBytes;
}
