package io.github.p3pandroid.steam;

import java.io.IOException;
import java.math.BigInteger;
import java.nio.ByteBuffer;
import java.nio.CharBuffer;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.KeyFactory;
import java.security.PublicKey;
import java.security.spec.RSAPublicKeySpec;
import java.util.Arrays;
import java.util.Base64;

import javax.crypto.Cipher;

/**
 * Signs in with the account's name and password, once, for a refresh token: the only thing that is kept. The password
 * goes out encrypted with the RSA key Steam gives for it, and is wiped as soon as that is done.
 */
public final class SteamLogin {
    private SteamLogin() {}

    static String encrypt(char[] password, String modulus, String exponent) throws IOException {
        ByteBuffer utf8 = StandardCharsets.UTF_8.encode(CharBuffer.wrap(password));
        byte[] plain = new byte[utf8.remaining()];
        utf8.get(plain);
        Arrays.fill(utf8.array(), (byte) 0);
        try {
            PublicKey key = KeyFactory.getInstance("RSA").generatePublic(
                    new RSAPublicKeySpec(new BigInteger(modulus, 16), new BigInteger(exponent, 16)));
            Cipher rsa = Cipher.getInstance("RSA/ECB/PKCS1Padding");
            rsa.init(Cipher.ENCRYPT_MODE, key);
            return Base64.getEncoder().encodeToString(rsa.doFinal(plain));
        } catch (GeneralSecurityException | NumberFormatException e) {
            throw new IOException("the password could not be encrypted");
        } finally {
            Arrays.fill(plain, (byte) 0);
        }
    }
}
