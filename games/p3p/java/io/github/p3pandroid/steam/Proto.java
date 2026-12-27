package io.github.p3pandroid.steam;

import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;

/**
 * Protocol Buffers' wire format, as much of it as Steam's messages need: a Writer that appends fields and a Message that
 * holds the parsed ones by number. The field numbers are written where the messages are built (SteamConnection,
 * SteamLogin, SteamSession); JavaSteam's .proto files are the reference for them.
 */
public final class Proto {
    private static final int VARINT = 0, FIXED64 = 1, BYTES = 2, FIXED32 = 5;

    private Proto() {}

    public static final class Writer {
        private final ByteArrayOutputStream out = new ByteArrayOutputStream();

        private void raw(long v) {
            while ((v & ~0x7FL) != 0) {
                out.write((int) (v & 0x7F) | 0x80);
                v >>>= 7;
            }
            out.write((int) v);
        }

        private void tag(int field, int wire) { raw(((long) field << 3) | wire); }

        /** uint64, int64, int32 (sign extended, as protobuf does) and enums. */
        public Writer varint(int field, long v) {
            tag(field, VARINT);
            raw(v);
            return this;
        }

        public Writer uint32(int field, int v) { return varint(field, v & 0xFFFFFFFFL); }

        public Writer bool(int field, boolean v) { return varint(field, v ? 1 : 0); }

        public Writer fixed64(int field, long v) {
            tag(field, FIXED64);
            for (int k = 0; k < 8; k++) out.write((int) (v >>> (8 * k)) & 0xFF);
            return this;
        }

        public Writer fixed32(int field, int v) {
            tag(field, FIXED32);
            for (int k = 0; k < 4; k++) out.write((v >>> (8 * k)) & 0xFF);
            return this;
        }

        public Writer bytes(int field, byte[] v) {
            tag(field, BYTES);
            raw(v.length);
            out.write(v, 0, v.length);
            return this;
        }

        public Writer string(int field, String v) { return bytes(field, v.getBytes(StandardCharsets.UTF_8)); }

        public Writer message(int field, Writer v) { return bytes(field, v.toByteArray()); }

        public byte[] toByteArray() { return out.toByteArray(); }
    }
}
