package io.github.p3pandroid.steam;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * The achievements of a game and the player's state, as Steam has them. An achievement is a bit of a stat; which one, its
 * name and its texts come from the game's schema, never from here.
 */
public final class Stats {
    public static final class Achievement {
        /** The game's own name for it (ACHIEVEMENT_000). */
        public final String api;
        /** Steam does not tell its description until it is unlocked. */
        public final boolean hidden;
        /** Only the game's own servers may change it. */
        public final boolean restricted;
        public final boolean unlocked;
        /** When, in seconds since 1970; 0 when it is not known. */
        public final long time;
        final int stat, bit;
        private final Map<String, Object> names, descriptions;

        Achievement(int stat, int bit, Map<String, Object> entry, boolean restricted, boolean unlocked, long time) {
            Map<String, Object> display = child(entry, "display");
            this.stat = stat;
            this.bit = bit;
            this.restricted = restricted;
            this.unlocked = unlocked;
            this.time = time;
            api = text(entry, "name");
            hidden = text(display, "hidden").equals("1");
            names = child(display, "name");
            descriptions = child(display, "desc");
        }

        /** In one of Steam's languages ("english", "brazilian"...), else in English. */
        public String name(String language) {
            String s = in(names, language);
            return s.isEmpty() ? api : s;
        }

        public String description(String language) { return in(descriptions, language); }

        private static String in(Map<String, Object> texts, String language) {
            String s = text(texts, language);
            return s.isEmpty() ? text(texts, "english") : s;
        }
    }

    // ---- the schema: Valve's binary KeyValues ----

    static List<Achievement> parse(byte[] schema, Map<Integer, Integer> values, Map<Integer, int[]> times) throws IOException {
        List<Achievement> out = new ArrayList<>();
        for (Object game : keyValues(schema).values()) {
            if (!(game instanceof Map)) continue;
            Map<String, Object> stats = child(cast(game), "stats");
            for (String id : stats.keySet()) {
                Map<String, Object> stat = child(stats, id), bits = child(stat, "bits");
                if (bits.isEmpty()) continue;
                int number = number(id);
                int[] when = times.get(number);
                Integer value = values.get(number);
                for (String key : bits.keySet()) {
                    Map<String, Object> entry = child(bits, key);
                    String at = text(entry, "bit");
                    int bit = number(at.isEmpty() ? key : at);
                    if (bit > 31) throw new IOException("steam: bit " + bit + " in the schema");
                    if (text(entry, "name").isEmpty()) continue;
                    out.add(new Achievement(number, bit, entry, restricted(stat) || restricted(entry),
                            value != null && (value >>> bit & 1) != 0, when == null || bit >= when.length ? 0 : when[bit] & 0xFFFFFFFFL));
                }
            }
        }
        return out;
    }

    // Who may set it: the player's client (0), or only a game server (1) or an official one (2).
    private static boolean restricted(Map<String, Object> entry) {
        String s = text(entry, "permission");
        return !s.isEmpty() && !s.equals("0");
    }

    private static int number(String s) throws IOException {
        try {
            int n = Integer.parseInt(s);
            if (n >= 0) return n;
        } catch (NumberFormatException ignored) {
        }
        throw new IOException("steam: a number was expected in the schema");
    }

    @SuppressWarnings("unchecked")
    private static Map<String, Object> cast(Object o) { return (Map<String, Object>) o; }

    static Map<String, Object> child(Map<String, Object> m, String key) {
        Object o = m.get(key);
        return o instanceof Map ? cast(o) : new HashMap<String, Object>();
    }

    static String text(Map<String, Object> m, String key) {
        Object o = m.get(key);
        return o == null || o instanceof Map ? "" : o.toString();
    }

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
