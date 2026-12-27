package io.github.p3pandroid.steam;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;

/**
 * The achievements of a game and the player's state, as Steam has them. An achievement is a bit of a stat; which one, its
 * name and its texts come from the game's schema, never from here.
 */
public final class Stats {
    // ---- the schema: Valve's binary KeyValues ----

    /** Keys in lower case: KeyValues does not tell them apart. */
    static Map<String, Object> keyValues(byte[] data) throws IOException {
        try {
            return object(ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN), 0);
        } catch (java.nio.BufferUnderflowException e) {
            throw new IOException("steam: the schema is cut");
        }
    }

    private static Map<String, Object> object(ByteBuffer b, int depth) throws IOException {
        if (depth > 32) throw new IOException("steam: the schema is too deep");
        Map<String, Object> out = new LinkedHashMap<>();
        while (depth > 0 || b.hasRemaining()) {
            int type = b.get();
            if (type == 8 || type == 11) return out;
            String key = string(b).toLowerCase(Locale.ROOT);
            if (type == 0) out.put(key, object(b, depth + 1));
            else if (type == 1) out.put(key, string(b));
            else if (type == 2 || type == 4 || type == 6) out.put(key, b.getInt());
            else if (type == 3) out.put(key, b.getFloat());
            else if (type == 7 || type == 10) out.put(key, b.getLong());
            else throw new IOException("steam: unknown type " + type + " in the schema");
        }
        return out;
    }

    private static String string(ByteBuffer b) {
        int from = b.position();
        while (b.get() != 0) { }
        return new String(b.array(), from, b.position() - 1 - from, StandardCharsets.UTF_8);
    }
}
