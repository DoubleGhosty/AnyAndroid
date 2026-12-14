package aa.host;

import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyInfo;
import java.nio.charset.StandardCharsets;
import java.security.KeyFactory;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.PublicKey;
import java.security.Signature;
import java.security.cert.X509Certificate;
import java.security.spec.ECGenParameterSpec;
import java.security.spec.MGF1ParameterSpec;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import javax.crypto.Cipher;
import javax.crypto.KeyAgreement;
import javax.crypto.KeyGenerator;
import javax.crypto.Mac;
import javax.crypto.SecretKey;
import javax.crypto.SecretKeyFactory;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.IvParameterSpec;
import javax.crypto.spec.OAEPParameterSpec;
import javax.crypto.spec.PSource;

/**
 * AndroidKeyStore through its public API on the real framework (AndroidKeyStoreProvider,
 * KeyStore2) and AnyAndroid's keystore2 service: keys generated in the keystore, used through
 * it, checked with the platform's software cryptography. Keys never leave the keystore: secret
 * and private key material is not printed, only what an application can observe.
 */
public final class KeystoreProbe {
  // KeyProperties.PURPOSE_*
  private static final int ENCRYPT = 1, DECRYPT = 2, SIGN = 4, VERIFY = 8, AGREE_KEY = 64;

  private KeystoreProbe() {}

  private static String outcome(java.util.concurrent.Callable<Object> body) {
    try {
      return String.valueOf(body.call());
    } catch (Exception e) {
      Throwable t = e;
      return t.getClass().getSimpleName();
    }
  }

  public static void main(String[] args) throws Exception {
    KeyStore ks = KeyStore.getInstance("AndroidKeyStore");
    ks.load(null);
    for (String alias : Collections.list(ks.aliases())) ks.deleteEntry(alias);
    System.out.println("magasin : fournisseur " + ks.getProvider().getName() + ", entrées " + ks.size());
    byte[] plain = "AnyAndroid garde ses clés".getBytes(StandardCharsets.UTF_8);

    // AES-GCM: the keystore chooses the nonce, the tag authenticates the associated data.
    KeyGenerator aesGen = KeyGenerator.getInstance("AES", "AndroidKeyStore");
    aesGen.init(new KeyGenParameterSpec.Builder("aes", ENCRYPT | DECRYPT).setBlockModes("GCM")
        .setEncryptionPaddings("NoPadding").setKeySize(256).build());
    SecretKey aes = aesGen.generateKey();
    Cipher enc = Cipher.getInstance("AES/GCM/NoPadding");
    enc.init(Cipher.ENCRYPT_MODE, aes);
    byte[] iv = enc.getIV();
    enc.updateAAD(new byte[] {1, 2, 3});
    byte[] sealed = enc.doFinal(plain);
    Cipher dec = Cipher.getInstance("AES/GCM/NoPadding");
    dec.init(Cipher.DECRYPT_MODE, aes, new GCMParameterSpec(128, iv));
    dec.updateAAD(new byte[] {1, 2, 3});
    boolean round = Arrays.equals(dec.doFinal(sealed), plain);
    byte[] tampered = sealed.clone();
    tampered[0] ^= 1;
    String bad = outcome(() -> {
      Cipher d = Cipher.getInstance("AES/GCM/NoPadding");
      d.init(Cipher.DECRYPT_MODE, aes, new GCMParameterSpec(128, iv));
      d.updateAAD(new byte[] {1, 2, 3});
      return d.doFinal(tampered).length;
    });
    String callerNonce = outcome(() -> {
      Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
      c.init(Cipher.ENCRYPT_MODE, aes, new GCMParameterSpec(128, new byte[12]));
      return "accepté";
    });
    System.out.println("AES-GCM : clé " + aes.getAlgorithm() + ", nonce " + iv.length + " octets, chiffré " + sealed.length
        + " octets, aller-retour " + round + ", altéré " + bad + ", nonce imposé " + callerNonce
        + ", format " + aes.getFormat() + ", encodée " + (aes.getEncoded() == null ? "non" : "oui"));

    // AES-CBC with PKCS#7: a random IV made by the keystore.
    KeyGenerator cbcGen = KeyGenerator.getInstance("AES", "AndroidKeyStore");
    cbcGen.init(new KeyGenParameterSpec.Builder("cbc", ENCRYPT | DECRYPT).setBlockModes("CBC")
        .setEncryptionPaddings("PKCS7Padding").setKeySize(128).build());
    SecretKey cbc = cbcGen.generateKey();
    Cipher cbcEnc = Cipher.getInstance("AES/CBC/PKCS7Padding");
    cbcEnc.init(Cipher.ENCRYPT_MODE, cbc);
    byte[] cbcText = cbcEnc.doFinal(plain);
    Cipher cbcDec = Cipher.getInstance("AES/CBC/PKCS7Padding");
    cbcDec.init(Cipher.DECRYPT_MODE, cbc, new IvParameterSpec(cbcEnc.getIV()));
    System.out.println("AES-CBC : IV " + cbcEnc.getIV().length + " octets, chiffré " + cbcText.length
        + " octets, aller-retour " + Arrays.equals(cbcDec.doFinal(cbcText), plain));

    // HMAC-SHA256: the same key gives the same MAC twice; the keystore checks a received one.
    KeyGenerator macGen = KeyGenerator.getInstance("HmacSHA256", "AndroidKeyStore");
    macGen.init(new KeyGenParameterSpec.Builder("hmac", SIGN | VERIFY).build());
    SecretKey hmacKey = macGen.generateKey();
    Mac mac = Mac.getInstance("HmacSHA256");
    mac.init(hmacKey);
    byte[] tag1 = mac.doFinal(plain);
    mac.init(hmacKey);
    byte[] tag2 = mac.doFinal(plain);
    System.out.println("HMAC : " + tag1.length + " octets, stable " + Arrays.equals(tag1, tag2));

    // ECDSA P-256: signed in the keystore, verified in software with the certificate's key.
    KeyPairGenerator ecGen = KeyPairGenerator.getInstance("EC", "AndroidKeyStore");
    ecGen.initialize(new KeyGenParameterSpec.Builder("ec", SIGN | VERIFY)
        .setAlgorithmParameterSpec(new ECGenParameterSpec("secp256r1")).setDigests("SHA-256", "NONE").build());
    KeyPair ec = ecGen.generateKeyPair();
    Signature signer = Signature.getInstance("SHA256withECDSA");
    signer.initSign(ec.getPrivate());
    signer.update(plain);
    byte[] ecSig = signer.sign();
    Signature verifier = Signature.getInstance("SHA256withECDSA", "AndroidOpenSSL");
    verifier.initVerify(KeyFactory.getInstance("EC").generatePublic(
        new java.security.spec.X509EncodedKeySpec(ec.getPublic().getEncoded())));
    verifier.update(plain);
    X509Certificate ecCert = (X509Certificate) ks.getCertificate("ec");
    String selfSigned = outcome(() -> {
      ecCert.verify(ecCert.getPublicKey());
      return true;
    });
    System.out.println("ECDSA : clé publique " + ec.getPublic().getAlgorithm() + ", vérifiée " + verifier.verify(ecSig)
        + ", certificat " + ecCert.getSubjectX500Principal().getName() + " auto-signé " + selfSigned
        + ", même clé " + Arrays.equals(ecCert.getPublicKey().getEncoded(), ec.getPublic().getEncoded()));

    // ECDH P-256: the keystore's secret equals the peer's, computed in software.
    KeyPairGenerator agreeGen = KeyPairGenerator.getInstance("EC", "AndroidKeyStore");
    agreeGen.initialize(new KeyGenParameterSpec.Builder("ecdh", AGREE_KEY)
        .setAlgorithmParameterSpec(new ECGenParameterSpec("secp256r1")).build());
    KeyPair mine = agreeGen.generateKeyPair();
    KeyPairGenerator softGen = KeyPairGenerator.getInstance("EC", "AndroidOpenSSL");
    softGen.initialize(new ECGenParameterSpec("secp256r1"));
    KeyPair peer = softGen.generateKeyPair();
    KeyAgreement ours = KeyAgreement.getInstance("ECDH", "AndroidKeyStore");
    ours.init(mine.getPrivate());
    ours.doPhase(peer.getPublic(), true);
    KeyAgreement theirs = KeyAgreement.getInstance("ECDH", "AndroidOpenSSL");
    theirs.init(peer.getPrivate());
    theirs.doPhase(KeyFactory.getInstance("EC").generatePublic(
        new java.security.spec.X509EncodedKeySpec(mine.getPublic().getEncoded())), true);
    byte[] secret = ours.generateSecret();
    System.out.println("ECDH : secret " + secret.length + " octets, partagé " + Arrays.equals(secret, theirs.generateSecret()));

    // RSA-2048: OAEP decryption and PKCS#1 signature in the keystore.
    KeyPairGenerator rsaGen = KeyPairGenerator.getInstance("RSA", "AndroidKeyStore");
    rsaGen.initialize(new KeyGenParameterSpec.Builder("rsa", ENCRYPT | DECRYPT | SIGN | VERIFY).setKeySize(2048)
        .setEncryptionPaddings("OAEPPadding").setSignaturePaddings("PKCS1").setDigests("SHA-256", "SHA-1").build());
    KeyPair rsa = rsaGen.generateKeyPair();
    Cipher oaep = Cipher.getInstance("RSA/ECB/OAEPPadding", "AndroidOpenSSL");
    OAEPParameterSpec oaepSpec = new OAEPParameterSpec("SHA-256", "MGF1", MGF1ParameterSpec.SHA1, PSource.PSpecified.DEFAULT);
    oaep.init(Cipher.ENCRYPT_MODE, KeyFactory.getInstance("RSA").generatePublic(
        new java.security.spec.X509EncodedKeySpec(rsa.getPublic().getEncoded())), oaepSpec);
    byte[] rsaText = oaep.doFinal(plain);
    Cipher rsaDec = Cipher.getInstance("RSA/ECB/OAEPPadding");
    rsaDec.init(Cipher.DECRYPT_MODE, rsa.getPrivate(), oaepSpec);
    Signature rsaSigner = Signature.getInstance("SHA256withRSA");
    rsaSigner.initSign(rsa.getPrivate());
    rsaSigner.update(plain);
    byte[] rsaSig = rsaSigner.sign();
    Signature rsaVerifier = Signature.getInstance("SHA256withRSA", "AndroidOpenSSL");
    rsaVerifier.initVerify(((X509Certificate) ks.getCertificate("rsa")).getPublicKey());
    rsaVerifier.update(plain);
    System.out.println("RSA : déchiffré " + Arrays.equals(rsaDec.doFinal(rsaText), plain) + ", signature " + rsaSig.length
        + " octets vérifiée " + rsaVerifier.verify(rsaSig));

    // What KeyInfo reports: a software keystore, keys made inside it.
    KeyInfo ecInfo = KeyFactory.getInstance("EC", "AndroidKeyStore").getKeySpec(ec.getPrivate(), KeyInfo.class);
    KeyInfo aesInfo = (KeyInfo) SecretKeyFactory.getInstance("AES", "AndroidKeyStore").getKeySpec(aes, KeyInfo.class);
    System.out.println("KeyInfo : EC " + ecInfo.getKeySize() + " bits, matériel sécurisé " + ecInfo.isInsideSecureHardware()
        + ", niveau " + ecInfo.getSecurityLevel() + ", origine " + ecInfo.getOrigin() + " ; AES " + aesInfo.getKeySize()
        + " bits, alias " + aesInfo.getKeystoreAlias());

    // Refusals of KeyMint and keystore2.
    String wrongPurpose = outcome(() -> {
      Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
      c.init(Cipher.ENCRYPT_MODE, hmacKey);
      return "accepté";
    });
    String attestation = outcome(() -> {
      KeyPairGenerator g = KeyPairGenerator.getInstance("EC", "AndroidKeyStore");
      g.initialize(new KeyGenParameterSpec.Builder("attested", SIGN)
          .setAlgorithmParameterSpec(new ECGenParameterSpec("secp256r1")).setDigests("SHA-256")
          .setAttestationChallenge(new byte[] {7}).build());
      return g.generateKeyPair().getPublic().getAlgorithm();
    });
    String strongBox = outcome(() -> {
      KeyGenerator g = KeyGenerator.getInstance("AES", "AndroidKeyStore");
      g.init(new KeyGenParameterSpec.Builder("strongbox", ENCRYPT | DECRYPT).setBlockModes("GCM")
          .setEncryptionPaddings("NoPadding").setIsStrongBoxBacked(true).build());
      return g.generateKey().getAlgorithm();
    });
    System.out.println("refus : mauvais usage " + wrongPurpose + ", attestation " + attestation
        + ", StrongBox " + strongBox);

    // Aliases, entries, deletion; a new KeyStore instance reads the same keys.
    KeyStore again = KeyStore.getInstance("AndroidKeyStore");
    again.load(null);
    List<String> aliases = new ArrayList<>(Collections.list(again.aliases()));
    Collections.sort(aliases);
    PrivateKey reloaded = (PrivateKey) again.getKey("ec", null);
    Signature reSigner = Signature.getInstance("SHA256withECDSA");
    reSigner.initSign(reloaded);
    reSigner.update(plain);
    byte[] reSig = reSigner.sign();
    Signature reVerifier = Signature.getInstance("SHA256withECDSA", "AndroidOpenSSL");
    PublicKey ecPublic = again.getCertificate("ec").getPublicKey();
    reVerifier.initVerify(ecPublic);
    reVerifier.update(plain);
    again.deleteEntry("cbc");
    System.out.println("entrées : " + aliases + ", clé EC relue signe " + reVerifier.verify(reSig)
        + ", entrée de clé " + again.isKeyEntry("aes") + ", cbc après suppression " + again.containsAlias("cbc")
        + ", reste " + again.size());

    // A trusted certificate entry (setCertificateEntry): only the certificate.
    again.setCertificateEntry("certificat", ecCert);
    System.out.println("certificat : entrée " + again.isCertificateEntry("certificat") + ", clé "
        + again.isKeyEntry("certificat") + ", même certificat " + ecCert.equals(again.getCertificate("certificat")));
    for (String alias : Collections.list(again.aliases())) again.deleteEntry(alias);
    System.out.println("nettoyé : " + again.size() + " entrée(s)");
  }
}
