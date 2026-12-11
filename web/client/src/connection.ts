// 서버와의 연결 하나. realtime-net의 C++ Client와 같은 규칙으로 동작함
//   - 접속하면 ClientHello를 먼저 보내고, ServerHello로 받은 간격마다 Ping을 보냄
//   - timeout 동안 아무것도 받지 못하면 끊고 다시 접속함
//   - 로그인하면 서버가 재접속 토큰을 주고, 끊겼다 다시 붙으면 그 토큰으로 세션을 이어 감
//   - 끊기면 1, 2, 4초…로 늘려 가며 reconnectMaxDelaySeconds까지 기다렸다가 다시 접속함
// 브라우저와 Node(22 이상)의 전역 WebSocket을 씀

import {
    canReconnectAfter,
    ControlType,
    DisconnectReason,
    makeControl,
    networkProtocolVersion,
    sessionTokenLength,
} from './control.js';
import { controlPacketId, PacketError, PacketReader, PacketSplitter, readBody, serialize, type PacketType } from '@realtime-net/packet';

export interface ConnectionOptions {
    // 예: ws://127.0.0.1:12345
    url: string;
    // ClientHello에 싣는 응용 프로토콜 버전(uint16). 서버와 다르면 서버가 VersionMismatch로 끊음
    protocolVersion: number;
    // 이 시간 안에 접속하지 못하면 실패
    connectTimeoutSeconds?: number;
    // 끊기면 이 값까지 늘려 가며 기다렸다가 다시 접속함. 0이면 다시 접속하지 않음
    reconnectMaxDelaySeconds?: number;
}

export interface DisconnectInfo {
    // 서버가 알리지 않고 끊겼으면 없음
    reason?: DisconnectReason;
    willReconnect: boolean;
}

type State = 'idle' | 'connecting' | 'connected' | 'waitingReconnect' | 'closed';

type Dispatcher = (body: Uint8Array) => void;

export class Connection {
    // 다시 접속할 때마다 onConnected부터 다시 불림
    onConnected?: () => void;
    onDisconnected?: (info: DisconnectInfo) => void;
    // 재접속했고 이전 세션이 이어짐. 로그인 상태가 그대로임
    onSessionResumed?: () => void;
    // 재접속했지만 세션이 이미 끝나 로그인부터 다시 해야 함
    onSessionLost?: () => void;

    private readonly url: string;
    private readonly protocolVersion: number;
    private readonly connectTimeout: number;
    private readonly reconnectMaxDelay: number;

    private readonly dispatchers = new Map<number, Dispatcher>();
    private readonly splitter = new PacketSplitter();

    private state: State = 'idle';
    private socket: WebSocket | null = null;
    private connectTimer: ReturnType<typeof setTimeout> | null = null;
    private heartbeatTimer: ReturnType<typeof setInterval> | null = null;
    private reconnectTimer: ReturnType<typeof setTimeout> | null = null;
    private reconnectAttempt = 0;
    private lastReceiveTime = 0;
    private sessionToken = '';
    private disconnectReason: DisconnectReason | undefined;
    // onConnected를 부른 연결이 아직 있음. onDisconnected와 짝을 맞춤
    private announced = false;
    private firstConnect: { resolve: () => void; reject: (error: Error) => void } | null = null;

    constructor(options: ConnectionOptions) {
        if (!Number.isInteger(options.protocolVersion) || options.protocolVersion < 0 || options.protocolVersion > 0xffff) {
            throw new RangeError('protocolVersion must be a uint16');
        }

        this.url = options.url;
        this.protocolVersion = options.protocolVersion;
        this.connectTimeout = (options.connectTimeoutSeconds ?? 5) * 1000;
        this.reconnectMaxDelay = (options.reconnectMaxDelaySeconds ?? 30) * 1000;
    }

    // 받은 패킷마다 handler를 부름. connect() 전에 등록
    // 등록하지 않은 id를 받거나 형식이 틀리면 연결을 끊음(서버와 같은 규칙)
    on<T>(type: PacketType<T>, handler: (packet: T) => void): void {
        if (this.dispatchers.has(type.id)) {
            throw new Error(`a handler for packet id ${type.id} is already registered`);
        }

        this.dispatchers.set(type.id, (body) => handler(readBody(type, body)));
    }

    // 새로 접속. 실패하면 reject하고 저절로 다시 시도하지는 않음
    // 아직 접속한 적 없거나, 접속에 실패했거나, 다시 접속하지 않고 닫혔을 때(close(), LoginTimeout 등) 부를 수 있음
    // 새 접속이라 이전 세션은 이어 가지 않음
    connect(): Promise<void> {
        if (!this.canConnect) {
            return Promise.reject(new Error('already connected or reconnecting'));
        }

        this.sessionToken = '';
        this.reconnectAttempt = 0;

        return new Promise((resolve, reject) => {
            this.firstConnect = { resolve, reject };
            this.open();
        });
    }

    // 연결이 없으면 버림
    send<T>(type: PacketType<T>, value: T): void {
        this.sendBytes(serialize(type, value));
    }

    // 세션이 있으면 Logout을 보내고 닫음. 다시 접속하지 않음
    close(): void {
        if (this.state === 'closed') {
            return;
        }

        if (this.sessionToken) {
            this.sendBytes(makeControl(ControlType.Logout));
        }

        this.state = 'closed';
        this.clearTimer('reconnect');
        this.sessionToken = '';
        this.firstConnect?.reject(new Error('closed before connecting'));
        this.firstConnect = null;
        this.dropSocket(1000);
        this.handleDisconnected();
    }

    // connect()를 부를 수 있음. 연결 중이거나 다시 접속하려고 기다리는 중이면 false
    get canConnect(): boolean {
        return this.state === 'idle' || this.state === 'closed';
    }

    get isConnected(): boolean {
        return this.state === 'connected';
    }

    // 로그인해서 서버에 세션이 있음
    get hasSession(): boolean {
        return this.sessionToken !== '';
    }

    private open(): void {
        this.state = 'connecting';
        this.disconnectReason = undefined;
        this.splitter.clear();

        let socket: WebSocket;

        try {
            socket = new WebSocket(this.url);
        } catch (error) {
            this.handleConnectFailed(error instanceof Error ? error.message : String(error));
            return;
        }

        socket.binaryType = 'arraybuffer';
        this.socket = socket;

        this.connectTimer = setTimeout(() => {
            this.dropSocket();
            this.handleConnectFailed('connect timed out');
        }, this.connectTimeout);

        socket.onopen = () => this.handleOpen();
        socket.onmessage = (event: MessageEvent) => this.handleMessage(event.data);
        socket.onclose = () => {
            const opened = this.state === 'connected';
            this.detach();

            if (opened) {
                this.handleDisconnected();
            } else if (this.state === 'connecting') {
                this.handleConnectFailed('could not connect');
            }
        };
    }

    private handleOpen(): void {
        this.clearTimer('connect');
        this.state = 'connected';
        this.reconnectAttempt = 0;
        this.lastReceiveTime = Date.now();
        this.sendBytes(
            makeControl(ControlType.ClientHello, (writer) => {
                writer.writeUInt16(networkProtocolVersion);
                writer.writeUInt16(this.protocolVersion);
            }),
        );

        if (this.sessionToken) {
            this.sendBytes(makeControl(ControlType.Resume, (writer) => writer.writeString(this.sessionToken)));
        }

        this.announced = true;
        this.firstConnect?.resolve();
        this.firstConnect = null;
        this.onConnected?.();
    }

    private handleConnectFailed(message: string): void {
        if (this.state !== 'connecting') {
            return;
        }

        if (this.firstConnect) {
            this.state = 'idle';
            this.firstConnect.reject(new Error(`${this.url}: ${message}`));
            this.firstConnect = null;
            return;
        }

        this.scheduleReconnect();
    }

    // 소켓이 닫혔거나 이쪽에서 끊음. 다시 접속할지 정하고 응용에 알림
    private handleDisconnected(): void {
        const reason = this.disconnectReason;
        this.disconnectReason = undefined;
        const reconnectable = reason === undefined || canReconnectAfter(reason);
        const willReconnect = this.state === 'connected' && reconnectable && this.reconnectMaxDelay > 0;

        if (!reconnectable) {
            this.sessionToken = '';
        }

        if (this.state === 'connected') {
            this.state = willReconnect ? 'waitingReconnect' : 'closed';
        }

        if (this.announced) {
            this.announced = false;
            this.onDisconnected?.({ reason, willReconnect });
        }

        if (willReconnect) {
            this.scheduleReconnect();
        }
    }

    private scheduleReconnect(): void {
        this.state = 'waitingReconnect';
        ++this.reconnectAttempt;
        const delay = Math.min(1000 * 2 ** Math.min(this.reconnectAttempt - 1, 30), this.reconnectMaxDelay);
        console.info(`[metaverse] reconnecting in ${delay / 1000}s (attempt ${this.reconnectAttempt})`);
        this.reconnectTimer = setTimeout(() => {
            this.reconnectTimer = null;

            if (this.state === 'waitingReconnect') {
                this.open();
            }
        }, delay);
    }

    private handleMessage(data: unknown): void {
        if (!(data instanceof ArrayBuffer)) {
            this.fail('received a text message');
            return;
        }

        this.lastReceiveTime = Date.now();

        try {
            this.splitter.push(new Uint8Array(data), (id, body) => {
                // 앞 패킷의 핸들러가 연결을 끊었으면 남은 패킷은 버림
                if (this.state === 'connected') {
                    this.dispatch(id, body);
                }
            });
        } catch (error) {
            this.fail(error instanceof Error ? error.message : String(error));
        }
    }

    private dispatch(id: number, body: Uint8Array): void {
        if (id === controlPacketId) {
            this.handleControl(body);
            return;
        }

        const dispatcher = this.dispatchers.get(id);

        if (!dispatcher) {
            throw new PacketError(`unknown packet id ${id}`);
        }

        dispatcher(body);
    }

    private handleControl(body: Uint8Array): void {
        const reader = new PacketReader(body);
        const type = reader.readUInt16() as ControlType;

        switch (type) {
            case ControlType.ServerHello: {
                const interval = reader.readUInt16();
                const timeout = reader.readUInt16();
                this.end(reader);
                this.startHeartbeat(interval * 1000, timeout * 1000);
                return;
            }
            case ControlType.Ping:
                this.end(reader);
                this.sendBytes(makeControl(ControlType.Pong));
                return;
            case ControlType.Pong:
                this.end(reader);
                return;
            case ControlType.SessionStarted: {
                const token = reader.readString();
                this.end(reader);

                if (token.length !== sessionTokenLength) {
                    throw new PacketError('invalid session token');
                }

                this.sessionToken = token;
                return;
            }
            case ControlType.SessionResumed:
                this.end(reader);
                console.info('[metaverse] session resumed');
                this.onSessionResumed?.();
                return;
            case ControlType.ResumeFailed:
                this.end(reader);
                console.info('[metaverse] session resume failed, login again');
                this.sessionToken = '';
                this.onSessionLost?.();
                return;
            case ControlType.Disconnect:
                this.disconnectReason = reader.readUInt16() as DisconnectReason;
                this.end(reader);
                console.info(`[metaverse] server is closing the connection: ${DisconnectReason[this.disconnectReason] ?? this.disconnectReason}`);
                return;
            default:
                throw new PacketError(`unknown control type ${type}`);
        }
    }

    private end(reader: PacketReader): void {
        if (!reader.isEnd()) {
            throw new PacketError('control packet has extra bytes');
        }
    }

    private startHeartbeat(interval: number, timeout: number): void {
        this.clearTimer('heartbeat');

        if (interval <= 0) {
            return;
        }

        const ping = makeControl(ControlType.Ping);
        this.heartbeatTimer = setInterval(() => {
            if (timeout > 0 && Date.now() - this.lastReceiveTime >= timeout) {
                this.fail('heartbeat timed out');
                return;
            }

            this.sendBytes(ping);
        }, interval);
    }

    // 형식이 틀린 패킷, 핸들러 예외, 하트비트 시간 초과. 끊고 다시 접속함
    private fail(message: string): void {
        if (this.state !== 'connected') {
            return;
        }

        console.error(`[metaverse] ${message}, closing the connection`);
        this.dropSocket();
        this.handleDisconnected();
    }

    private sendBytes(bytes: Uint8Array<ArrayBuffer>): void {
        if (this.state === 'connected' && this.socket?.readyState === WebSocket.OPEN) {
            this.socket.send(bytes);
        }
    }

    // 소켓의 이벤트를 떼고 닫음. 닫히는 동안 오는 이벤트는 보지 않음
    private dropSocket(code?: number): void {
        const socket = this.socket;
        this.detach();

        if (socket && socket.readyState !== WebSocket.CLOSED && socket.readyState !== WebSocket.CLOSING) {
            socket.close(code);
        }
    }

    private detach(): void {
        this.clearTimer('connect');
        this.clearTimer('heartbeat');

        if (this.socket) {
            this.socket.onopen = null;
            this.socket.onmessage = null;
            this.socket.onclose = null;
            this.socket = null;
        }
    }

    private clearTimer(which: 'connect' | 'heartbeat' | 'reconnect'): void {
        if (which === 'connect' && this.connectTimer !== null) {
            clearTimeout(this.connectTimer);
            this.connectTimer = null;
        } else if (which === 'heartbeat' && this.heartbeatTimer !== null) {
            clearInterval(this.heartbeatTimer);
            this.heartbeatTimer = null;
        } else if (which === 'reconnect' && this.reconnectTimer !== null) {
            clearTimeout(this.reconnectTimer);
            this.reconnectTimer = null;
        }
    }
}
