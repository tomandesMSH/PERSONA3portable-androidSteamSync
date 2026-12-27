package io.github.p3pandroid.steam;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;
import java.util.List;
import java.util.zip.GZIPOutputStream;

/** Steam on the desktop JVM, without Steam: the wire format, the WebSocket framing and the packets. */
public class SteamTest {
    static void check(boolean ok, String what) { if (!ok) throw new AssertionError(what); }

    static byte[] hex(String s) {
        byte[] b = new byte[s.length() / 2];
        for (int k = 0; k < b.length; k++) b[k] = (byte) Integer.parseInt(s.substring(2 * k, 2 * k + 2), 16);
        return b;
    }

    static void fails(byte[] b, String what) {
        try {
            Proto.Message.parse(b);
        } catch (IOException e) {
            return;
        }
        throw new AssertionError(what);
    }

    static void proto() throws Exception {
        // The examples of protobuf's own encoding guide.
        check(Arrays.equals(new Proto.Writer().varint(1, 150).toByteArray(), hex("089601")), "varint 150");
        check(Arrays.equals(new Proto.Writer().string(2, "testing").toByteArray(), hex("120774657374696e67")), "string");
        check(Arrays.equals(new Proto.Writer().message(3, new Proto.Writer().varint(1, 150)).toByteArray(), hex("1a03089601")), "message");
        check(Arrays.equals(new Proto.Writer().varint(1, -2).toByteArray(), hex("08feffffffffffffffff01")), "int32 -2");
        check(Arrays.equals(new Proto.Writer().uint32(1, -500).toByteArray(), hex("088cfcffff0f")), "uint32 of a negative int");
        check(Arrays.equals(new Proto.Writer().fixed32(1, 0x01020304).toByteArray(), hex("0d04030201")), "fixed32");
        check(Arrays.equals(new Proto.Writer().fixed64(2, 1809700).toByteArray(), hex("11249d1b0000000000")), "fixed64");
        Proto.Message m = Proto.Message.parse(new Proto.Writer().fixed64(1, 0x0110000100000001L).varint(2, -7)
                .string(300, "ñ").bool(4, true).fixed32(5, Float.floatToIntBits(2.5f)).varint(2, -8)
                .message(6, new Proto.Writer().varint(1, 3)).message(6, new Proto.Writer().varint(1, 4)).toByteArray());
        check(m.number(1, 0) == 0x0110000100000001L && m.integer(2, 0) == -8, "numbers, the last one wins");
        check(m.string(300).equals("ñ") && m.bool(4) && m.real(5, 0) == 2.5f, "string, bool, float");
        check(m.messages(6).size() == 2 && m.messages(6).get(1).number(1, 0) == 4, "repeated messages");
        check(m.number(99, 42) == 42 && m.string(99).isEmpty() && !m.has(99) && m.has(300), "absent fields");
        fails(hex("0896"), "cut varint");
        fails(hex("1207746573"), "cut string");
        fails(hex("0d0403"), "cut fixed32");
        fails(hex("12ffffffff0f"), "length past the end");
        fails(hex("08ffffffffffffffffffffff01"), "endless varint");
    }

    static byte[] frame(int first, byte[] data) {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        b.write(first);
        if (data.length < 126) b.write(data.length);
        else {
            b.write(126);
            b.write(data.length >> 8);
            b.write(data.length);
        }
        b.write(data, 0, data.length);
        return b.toByteArray();
    }

    static byte[] join(byte[]... parts) {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        for (byte[] p : parts) b.write(p, 0, p.length);
        return b.toByteArray();
    }

    static void webSocket() throws Exception {
        check(WebSocket.accept("dGhlIHNhbXBsZSBub25jZQ==").equals("s3pPLMBiTxaQ9kYGzzhZRbK+xOo="), "RFC 6455's accept key");
        byte[] big = new byte[300];
        Arrays.fill(big, (byte) 7);
        ByteArrayOutputStream sent = new ByteArrayOutputStream();
        WebSocket ws = new WebSocket(null, new ByteArrayInputStream(join(frame(0x82, big), frame(0x02, new byte[] {1, 2}),
                frame(0x89, new byte[] {9}), frame(0x80, new byte[] {3}), frame(0x88, new byte[0]))), sent);
        check(Arrays.equals(ws.receive(), big), "16-bit length");
        check(Arrays.equals(ws.receive(), new byte[] {1, 2, 3}), "fragments with a ping between");
        byte[] pong = sent.toByteArray();
        check(pong.length == 7 && (pong[0] & 0xFF) == 0x8A && (pong[1] & 0xFF) == 0x81 && (pong[6] ^ pong[2]) == 9, "masked pong");
        check(ws.receive() == null, "close");
        for (int n : new int[] {0, 125, 126, 65535, 65536}) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            new WebSocket(null, new ByteArrayInputStream(new byte[0]), out).send(new byte[n]);
            check(out.size() == n + 6 + (n < 126 ? 0 : n < 65536 ? 2 : 8), "frame of " + n);
        }
        for (byte[] bad : new byte[][] {frame(0x81, new byte[1]), frame(0x80, new byte[1]), hex("827f7fffffffffffffff"), hex("8205aa")}) {
            try {
                new WebSocket(null, new ByteArrayInputStream(bad), new ByteArrayOutputStream()).receive();
                throw new AssertionError("a bad frame was taken");
            } catch (IOException expected) {
            }
        }
    }

    static byte[] sized(byte[] m) {
        return ByteBuffer.allocate(4 + m.length).order(ByteOrder.LITTLE_ENDIAN).putInt(m.length).put(m).array();
    }

    static void packets() throws Exception {
        byte[] none = new byte[0];
        byte[] one = SteamConnection.pack(751, new Proto.Writer().varint(2, 5).toByteArray(), new Proto.Writer().varint(1, 1).toByteArray());
        check((one[3] & 0x80) != 0 && SteamConnection.unpack(one).get(0).emsg == 751, "protobuf flag");
        byte[] both = join(sized(one), sized(SteamConnection.pack(9600, none, none)));
        ByteArrayOutputStream zip = new ByteArrayOutputStream();
        try (GZIPOutputStream g = new GZIPOutputStream(zip)) { g.write(both); }
        for (Proto.Writer body : new Proto.Writer[] {new Proto.Writer().bytes(2, both),
                new Proto.Writer().varint(1, both.length).bytes(2, zip.toByteArray())}) {
            List<SteamConnection.Packet> l = SteamConnection.unpack(SteamConnection.pack(1, none, body.toByteArray()));
            check(l.size() == 2 && l.get(0).header.integer(2, 0) == 5 && l.get(0).body().integer(1, 0) == 1 && l.get(1).emsg == 9600, "Multi");
        }
        check(SteamConnection.parseServers("{\"serverlist\":[{\"endpoint\":\"cmp1-fra1.steamserver.net:27020\",\"legacy_endpoint\":\"x:1\"}]}")
                .equals(Arrays.asList("cmp1-fra1.steamserver.net:27020")), "server list");
    }

    public static void main(String[] args) throws Exception {
        proto();
        webSocket();
        packets();
        System.out.println("steam checks passed");
    }
}
