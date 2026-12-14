// 엔진(게임) 서버에 붙는 클라이언트. 연결과 입장권 로그인, 닉네임을 맡고, 콘텐츠 패킷은 on()과 send()로 주고받음
//
//   const client = new EngineClient({ url: 'ws://127.0.0.1:12345', contentProtocolVersion: 1 });
//   client.on(Said, (packet) => ...);         // 콘텐츠 패킷 핸들러는 connect() 전에 등록
//   await client.connect();
//   const login = await client.loginWithTicket(await auth.ticket('my-game'));  // 입장권은 로그인 API 서버(AuthClient)에서 받음
//   if (!login.nickname) await client.setNickname('봉봉곰');
//   // onEntered가 불리면 콘텐츠 패킷을 보낼 수 있음

import { Client, type ClientSettings, type DisconnectInfo } from '@realtime-net/client';
import {
    AuthProvider,
    isValidNickname,
    LoginResult,
    LoginResultPacket,
    makeProtocolVersion,
    maxTicketBytes,
    SetNickname,
    SetNicknameResult,
    SetNicknameResultPacket,
    TicketLogin,
} from '@metaverse/protocol';
import type { PacketType } from '@realtime-net/client';
import { WorldClient, type WorldClientOptions } from './world-client.js';

export interface EngineClientOptions extends Omit<ClientSettings, 'protocolVersion'> {
    // 카트리지의 프로토콜 버전(0~255). 서버 카트리지의 getProtocolVersion()과 같아야 접속됨
    contentProtocolVersion: number;
    // 월드(위치 동기화) 보간 설정
    world?: WorldClientOptions;
}

export interface EnteredUser {
    userId: bigint;
    provider: AuthProvider;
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

    readonly connection: Client;
    // 서버 카트리지가 월드를 켰을 때 쓰는 위치 동기화 상태. 켜지 않았으면 self가 계속 null
    readonly world: WorldClient;

    private userIdValue: bigint | null = null;
    private providerValue = AuthProvider.Guest;
    private nicknameValue = '';

    private readonly logins = new PendingQueue<LoginResultPacket>();
    private readonly nicknames = new PendingQueue<SetNicknameResultPacket>();

    constructor(options: EngineClientOptions) {
        this.connection = new Client({
            ...options,
            protocolVersion: makeProtocolVersion(options.contentProtocolVersion),
        });

        this.connection.registerHandler(LoginResultPacket, (packet) => this.handleLoginResult(packet));
        this.connection.registerHandler(SetNicknameResultPacket, (packet) => this.handleSetNicknameResult(packet));
        this.world = new WorldClient(this.connection, options.world);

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

    // 로그인한 계정의 방식. 로그인 전이면 의미 없음
    get provider(): AuthProvider {
        return this.providerValue;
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
        this.connection.registerHandler(type, handler);
    }

    send<T>(type: PacketType<T>, value: T): void {
        this.connection.send(type, value);
    }

    connect(): Promise<void> {
        return this.connection.connect();
    }

    close(): void {
        this.connection.quit();
    }

    // 로그인 API 서버(AuthClient.ticket())에서 받은 입장권으로 로그인. 입장권은 한 번만 쓸 수 있음
    // 같은 계정이 이미 접속해 있으면 AccountInUse. replaceExisting을 켜고 새 입장권으로 다시 부르면 기존 세션을 끝내고 들어감
    loginWithTicket(ticket: string, options: { replaceExisting?: boolean } = {}): Promise<LoginResultPacket> {
        const size = encoder.encode(ticket).length;

        if (size === 0 || size > maxTicketBytes) {
            return Promise.resolve(failedLogin(LoginResult.InvalidTicket));
        }

        return this.request(this.logins, () =>
            this.connection.send(TicketLogin, { ticket, replaceExisting: options.replaceExisting ?? false }),
        );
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
        this.providerValue = packet.provider;
        this.nicknameValue = packet.nickname;

        if (packet.nickname) {
            this.onEntered?.({ userId: packet.userId, provider: packet.provider, nickname: packet.nickname });
        }
    }

    private handleSetNicknameResult(packet: SetNicknameResultPacket): void {
        this.nicknames.resolve(packet);

        if (packet.result === SetNicknameResult.Ok && this.userIdValue !== null) {
            this.nicknameValue = packet.nickname;
            this.onEntered?.({ userId: this.userIdValue, provider: this.providerValue, nickname: packet.nickname });
        }
    }

    private rejectPending(error: Error): void {
        this.logins.rejectAll(error);
        this.nicknames.rejectAll(error);
    }

    private clearUser(): void {
        const wasLoggedIn = this.userIdValue !== null;
        this.world.clear();
        this.userIdValue = null;
        this.providerValue = AuthProvider.Guest;
        this.nicknameValue = '';

        if (wasLoggedIn) {
            this.onLoggedOut?.();
        }
    }
}

function failedLogin(result: LoginResult): LoginResultPacket {
    return { result, userId: 0n, provider: AuthProvider.Guest, nickname: '' };
}
