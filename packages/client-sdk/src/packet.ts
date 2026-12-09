// realtime-net 패킷 형식
//   | size (2바이트) | id (2바이트) | body (size - 4 바이트) |
// size는 헤더를 포함한 전체 길이, 모든 정수와 실수는 little-endian. 문자열은 UTF-8 바이트 길이(uint16) 뒤에 바이트
// int32는 2의 보수, float32는 IEEE 754 binary32

// 헤더를 포함한 패킷 최대 크기
export const maxPacketSize = 4096;
export const packetHeaderSize = 4;

// 0은 엔진 제어 패킷(하트비트 등)용. 응용 패킷 id는 이 값부터 사용
export const controlPacketId = 0;
export const firstAppPacketId = 1;

// 받은 바이트의 형식이 틀림. 서버가 보낸 값이 이상하면 연결을 끊음
export class PacketError extends Error {}

const encoder = new TextEncoder();
const decoder = new TextDecoder('utf-8', { fatal: true });
// float32 변환용
const scratch = new DataView(new ArrayBuffer(4));

export class PacketReader {
    private position = 0;

    constructor(private readonly data: Uint8Array) {}

    readUInt16(): number {
        this.need(2);
        const value = this.data[this.position] | (this.data[this.position + 1] << 8);
        this.position += 2;
        return value;
    }

    readUInt64(): bigint {
        this.need(8);
        let value = 0n;

        for (let i = 7; i >= 0; --i) {
            value = (value << 8n) | BigInt(this.data[this.position + i]);
        }

        this.position += 8;
        return value;
    }

    readInt32(): number {
        this.need(4);
        const value =
            this.data[this.position] |
            (this.data[this.position + 1] << 8) |
            (this.data[this.position + 2] << 16) |
            (this.data[this.position + 3] << 24);
        this.position += 4;
        return value;
    }

    // NaN, 무한대도 그대로 읽음. 쓰는 쪽에서 Number.isFinite()로 걸러야 함
    readFloat32(): number {
        scratch.setInt32(0, this.readInt32(), true);
        return scratch.getFloat32(0, true);
    }

    readString(): string {
        const length = this.readUInt16();
        this.need(length);
        const bytes = this.data.subarray(this.position, this.position + length);
        this.position += length;

        try {
            return decoder.decode(bytes);
        } catch {
            throw new PacketError('string is not valid UTF-8');
        }
    }

    isEnd(): boolean {
        return this.position === this.data.length;
    }

    private need(size: number): void {
        if (this.data.length - this.position < size) {
            throw new PacketError('packet is shorter than expected');
        }
    }
}

export class PacketWriter {
    private bytes: number[] = [0, 0];

    constructor(id: number) {
        this.writeUInt16(id);
    }

    writeUInt16(value: number): void {
        if (!Number.isInteger(value) || value < 0 || value > 0xffff) {
            throw new RangeError(`not a uint16: ${value}`);
        }

        this.bytes.push(value & 0xff, value >> 8);
    }

    writeUInt64(value: bigint): void {
        if (value < 0n || value > 0xffff_ffff_ffff_ffffn) {
            throw new RangeError(`not a uint64: ${value}`);
        }

        for (let shift = 0n; shift < 64n; shift += 8n) {
            this.bytes.push(Number((value >> shift) & 0xffn));
        }
    }

    writeInt32(value: number): void {
        if (!Number.isInteger(value) || value < -0x8000_0000 || value > 0x7fff_ffff) {
            throw new RangeError(`not an int32: ${value}`);
        }

        this.bytes.push(value & 0xff, (value >> 8) & 0xff, (value >> 16) & 0xff, (value >>> 24) & 0xff);
    }

    // float32로 반올림해 씀. NaN, 무한대는 서버가 조작된 패킷으로 보므로 RangeError
    writeFloat32(value: number): void {
        if (!Number.isFinite(value)) {
            throw new RangeError(`not a finite number: ${value}`);
        }

        scratch.setFloat32(0, value, true);
        this.writeInt32(scratch.getInt32(0, true));
    }

    writeString(value: string): void {
        const encoded = encoder.encode(value);
        this.writeUInt16(encoded.length);

        for (const byte of encoded) {
            this.bytes.push(byte);
        }
    }

    // 헤더의 size를 채운 전송용 바이트. 최대 크기를 넘으면 RangeError
    finish(): Uint8Array<ArrayBuffer> {
        const size = this.bytes.length;

        if (size > maxPacketSize) {
            throw new RangeError(`packet is ${size} bytes, larger than ${maxPacketSize}`);
        }

        this.bytes[0] = size & 0xff;
        this.bytes[1] = size >> 8;
        return Uint8Array.from(this.bytes);
    }
}

// 패킷 하나의 id와 본문 형식. 서버의 realtimenet::Packet과 같은 순서로 읽고 씀
// read는 형식이 틀리면 PacketError를 던지고, 본문을 끝까지 읽어야 함(남으면 오류로 봄)
export interface PacketType<T> {
    readonly id: number;
    readonly name: string;
    read(reader: PacketReader): T;
    write(writer: PacketWriter, value: T): void;
}

export function definePacket<T>(
    name: string,
    id: number,
    format: { read(reader: PacketReader): T; write(writer: PacketWriter, value: T): void },
): PacketType<T> {
    if (!Number.isInteger(id) || id < firstAppPacketId || id > 0xffff) {
        throw new RangeError(`packet ${name}: id must be ${firstAppPacketId} to 65535`);
    }

    return { id, name, read: format.read, write: format.write };
}

export function serialize<T>(type: PacketType<T>, value: T): Uint8Array<ArrayBuffer> {
    const writer = new PacketWriter(type.id);
    type.write(writer, value);
    return writer.finish();
}

// 본문 전체를 읽음. 남는 바이트가 있으면 PacketError
export function readBody<T>(type: PacketType<T>, body: Uint8Array): T {
    const reader = new PacketReader(body);
    const value = type.read(reader);

    if (!reader.isEnd()) {
        throw new PacketError(`packet ${type.name} has extra bytes`);
    }

    return value;
}

// 받은 바이트를 이어 붙여 패킷 단위로 나눔. WebSocket 메시지 경계는 보지 않음
export class PacketSplitter {
    private buffer = new Uint8Array(0);

    // 완성된 패킷마다 (id, body)를 넘김. 크기가 틀리면 PacketError
    push(chunk: Uint8Array, onPacket: (id: number, body: Uint8Array) => void): void {
        const joined = new Uint8Array(this.buffer.length + chunk.length);
        joined.set(this.buffer);
        joined.set(chunk, this.buffer.length);

        let offset = 0;

        while (joined.length - offset >= packetHeaderSize) {
            const size = joined[offset] | (joined[offset + 1] << 8);

            if (size < packetHeaderSize || size > maxPacketSize) {
                throw new PacketError(`invalid packet size ${size}`);
            }

            if (joined.length - offset < size) {
                break;
            }

            const id = joined[offset + 2] | (joined[offset + 3] << 8);
            onPacket(id, joined.slice(offset + packetHeaderSize, offset + size));
            offset += size;
        }

        this.buffer = joined.slice(offset);
    }

    clear(): void {
        this.buffer = new Uint8Array(0);
    }
}
