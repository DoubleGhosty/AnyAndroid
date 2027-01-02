package aa.host.services;

import android.hardware.security.keymint.KeyParameter;
import android.hardware.security.keymint.KeyParameterValue;
import android.os.Binder;
import android.os.ServiceSpecificException;
import android.system.keystore2.Authorization;
import android.system.keystore2.CreateOperationResponse;
import android.system.keystore2.IKeystoreOperation;
import android.system.keystore2.IKeystoreSecurityLevel;
import android.system.keystore2.IKeystoreService;
import android.system.keystore2.KeyDescriptor;
import android.system.keystore2.KeyEntryResponse;
import android.system.keystore2.KeyMetadata;
import android.system.keystore2.KeyParameters;
import android.system.keystore2.OperationChallenge;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.math.BigInteger;
import java.nio.file.Files;
import java.security.GeneralSecurityException;
import java.security.KeyFactory;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.PrivateKey;
import java.security.Provider;
import java.security.PublicKey;
import java.security.SecureRandom;
import java.security.Security;
import java.security.Signature;
import java.security.interfaces.ECPrivateKey;
import java.security.interfaces.RSAPrivateCrtKey;
import java.security.spec.ECFieldFp;
import java.security.spec.ECGenParameterSpec;
import java.security.spec.ECParameterSpec;
import java.security.spec.ECPoint;
import java.security.spec.ECPublicKeySpec;
import java.security.spec.MGF1ParameterSpec;
import java.security.spec.PKCS8EncodedKeySpec;
import java.security.spec.RSAKeyGenParameterSpec;
import java.security.spec.RSAPublicKeySpec;
import java.security.spec.X509EncodedKeySpec;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Calendar;
import java.util.List;
import java.util.Map;
import java.util.TimeZone;
import java.util.TreeMap;
import javax.crypto.AEADBadTagException;
import javax.crypto.BadPaddingException;
import javax.crypto.Cipher;
import javax.crypto.IllegalBlockSizeException;
import javax.crypto.KeyAgreement;
import javax.crypto.Mac;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.IvParameterSpec;
import javax.crypto.spec.OAEPParameterSpec;
import javax.crypto.spec.PSource;
import javax.crypto.spec.SecretKeySpec;

/**
 * keystore2 ("android.system.keystore2.IKeystoreService/default") with a software KeyMint
 * behind it, the service AndroidKeyStoreProvider talks to (KeyStore2, KeyStoreSecurityLevel,
 * KeyStoreOperation of the framework).
 *
 * <p>What is reproduced: keys of the caller's namespace (Domain.APP by alias, Domain.KEY_ID by
 * the id keystore2 gives each key), kept in the application's data (/data/misc/keystore here, a
 * file of AnyAndroid's format, keystore2's being an SQLite database of KeyMint blobs);
 * generation and import of AES, HMAC, EC (P-224 to P-521) and RSA keys with KeyMint's checks of
 * their parameters; the X.509 certificate of an asymmetric key (CERTIFICATE_SUBJECT, _SERIAL,
 * _NOT_BEFORE, _NOT_AFTER; self-signed when the key may sign, else with an empty signature, as
 * KeyMint does without an attestation key); the operations of the private and secret keys (AES
 * GCM, CBC, CTR and ECB, HMAC, ECDSA, ECDH, RSA PKCS#1, PSS, OAEP and raw), with the nonce KeyMint
 * makes for an encryption that brings none; the authorization checks of createOperation
 * (purpose, block mode, padding, digest, MAC length, validity dates, the verification of the
 * person by the device's credential, for a time or for that operation alone); certificate entries
 * (updateSubcomponent), listing and deletion.
 *
 * <p>The security level asked for (TRUSTED_ENVIRONMENT, the framework's default) is served by
 * this software implementation and every key reports SecurityLevel.SOFTWARE (KeyInfo: not inside
 * secure hardware). Not done: attestation (no attestation key is provisioned:
 * ATTESTATION_KEYS_NOT_PROVISIONED), StrongBox (HARDWARE_TYPE_UNAVAILABLE), grants, wrapped
 * key import, Curve 25519, Triple DES.
 */
public final class KeystoreService extends IKeystoreService.Stub {
  public static final String NAME = "android.system.keystore2.IKeystoreService/default";

  // android.system.keystore2.Domain
  static final int DOMAIN_APP = 0, DOMAIN_BLOB = 3, DOMAIN_KEY_ID = 4;
  // android.hardware.security.keymint.SecurityLevel
  static final int SECURITY_SOFTWARE = 0, SECURITY_TEE = 1, SECURITY_STRONGBOX = 2, SECURITY_KEYSTORE = 100;
  // android.system.keystore2.ResponseCode
  static final int SYSTEM_ERROR = 4, PERMISSION_DENIED = 6, KEY_NOT_FOUND = 7, VALUE_CORRUPTED = 8, INVALID_ARGUMENT = 20;
  // android.hardware.security.keymint.ErrorCode
  static final int UNSUPPORTED_PURPOSE = -2, INCOMPATIBLE_PURPOSE = -3, UNSUPPORTED_ALGORITHM = -4,
      UNSUPPORTED_KEY_SIZE = -6, UNSUPPORTED_BLOCK_MODE = -7, INCOMPATIBLE_BLOCK_MODE = -8,
      UNSUPPORTED_MAC_LENGTH = -9, UNSUPPORTED_PADDING_MODE = -10, INCOMPATIBLE_PADDING_MODE = -11,
      UNSUPPORTED_DIGEST = -12, INCOMPATIBLE_DIGEST = -13, INVALID_INPUT_LENGTH = -21, KEY_NOT_YET_VALID = -24,
      KEY_EXPIRED = -25, KEY_USER_NOT_AUTHENTICATED = -26, INVALID_OPERATION_HANDLE = -28, VERIFICATION_FAILED = -30,
      KM_INVALID_ARGUMENT = -38, IMPORT_PARAMETER_MISMATCH = -44, CALLER_NONCE_PROHIBITED = -55,
      MISSING_NONCE = -51, INVALID_NONCE = -52, MISSING_MAC_LENGTH = -53, INVALID_MAC_LENGTH = -57,
      MISSING_MIN_MAC_LENGTH = -58, UNSUPPORTED_MIN_MAC_LENGTH = -59, UNSUPPORTED_EC_CURVE = -61, INVALID_KEY_BLOB = -33,
      HARDWARE_TYPE_UNAVAILABLE = -68, ATTESTATION_KEYS_NOT_PROVISIONED = -74, STORAGE_KEY_UNSUPPORTED = -77,
      UNIMPLEMENTED = -100, UNKNOWN_ERROR = -1000;

  // android.hardware.security.keymint.TagType
  static final int ENUM = 0x10000000, ENUM_REP = 0x20000000, UINT = 0x30000000, UINT_REP = 0x40000000,
      ULONG = 0x50000000, DATE = 0x60000000, BOOL = 0x70000000, BIGNUM = 0x80000000, BYTES = 0x90000000,
      ULONG_REP = 0xA0000000;
  // android.hardware.security.keymint.Tag
  static final int PURPOSE = ENUM_REP | 1, ALGORITHM = ENUM | 2, KEY_SIZE = UINT | 3, BLOCK_MODE = ENUM_REP | 4,
      DIGEST = ENUM_REP | 5, PADDING = ENUM_REP | 6, CALLER_NONCE = BOOL | 7, MIN_MAC_LENGTH = UINT | 8,
      EC_CURVE = ENUM | 10, RSA_PUBLIC_EXPONENT = ULONG | 200, INCLUDE_UNIQUE_ID = BOOL | 202,
      RSA_OAEP_MGF_DIGEST = ENUM_REP | 203, ACTIVE_DATETIME = DATE | 400, ORIGINATION_EXPIRE_DATETIME = DATE | 401,
      USAGE_EXPIRE_DATETIME = DATE | 402, USER_ID = UINT | 501, USER_SECURE_ID = ULONG_REP | 502,
      NO_AUTH_REQUIRED = BOOL | 503, USER_AUTH_TYPE = ENUM | 504, AUTH_TIMEOUT = UINT | 505,
      APPLICATION_ID = BYTES | 601, APPLICATION_DATA = BYTES | 700,
      CREATION_DATETIME = DATE | 701, ORIGIN = ENUM | 702, ATTESTATION_CHALLENGE = BYTES | 708,
      ATTESTATION_APPLICATION_ID = BYTES | 709, ASSOCIATED_DATA = BYTES | 1000, NONCE = BYTES | 1001,
      MAC_LENGTH = UINT | 1003, RESET_SINCE_ID_ROTATION = BOOL | 1004, CERTIFICATE_SERIAL = BIGNUM | 1006,
      CERTIFICATE_SUBJECT = BYTES | 1007, CERTIFICATE_NOT_BEFORE = DATE | 1008, CERTIFICATE_NOT_AFTER = DATE | 1009;
  // Algorithm, BlockMode, PaddingMode, Digest, EcCurve, KeyPurpose, KeyOrigin
  static final int RSA = 1, EC = 3, AES = 32, HMAC = 128;
  static final int ECB = 1, CBC = 2, CTR = 3, GCM = 32;
  static final int PAD_NONE = 1, RSA_OAEP = 2, RSA_PSS = 3, RSA_PKCS1_ENCRYPT = 4, RSA_PKCS1_SIGN = 5, PKCS7 = 64;
  static final int DIGEST_NONE = 0, MD5 = 1, SHA1 = 2, SHA_224 = 3, SHA_256 = 4, SHA_384 = 5, SHA_512 = 6;
  static final int P_224 = 0, P_256 = 1, P_384 = 2, P_521 = 3;
  static final int ENCRYPT = 0, DECRYPT = 1, SIGN = 2, VERIFY = 3, AGREE_KEY = 6;
  static final int ORIGIN_GENERATED = 0, ORIGIN_IMPORTED = 2;

  /** The end of time of a certificate without CERTIFICATE_NOT_AFTER (keystore2's default, 9999-12-31). */
  private static final long NOT_AFTER_DEFAULT = 253402300799000L;

  /** A key or a certificate entry of a namespace (keystore2's keyentry row with its blobs). */
  static final class Entry {
    long id;
    int uid;
    String alias;
    /** The key's algorithm, or -1 for an entry with certificates only. */
    int algorithm = -1;
    /** The secret key's bytes, or the private key's PKCS#8 encoding. */
    byte[] material;
    byte[] certificate;
    byte[] certificateChain;
    /** The characteristics KeyMint enforces (KeyCharacteristics of the software level). */
    final List<KeyParameter> characteristics = new ArrayList<>();
    long creationTime;
    long modificationTime;
  }

  private final File store;
  private final Map<Long, Entry> entries = new TreeMap<>();
  private long nextId = 1;
  private final SecureRandom random = new SecureRandom();
  private final SecurityLevel level = new SecurityLevel();

  public KeystoreService(PackageService packages) {
    this(new File("/data/misc/keystore/aa-keystore.bin"));
    // IKeystoreMaintenance.clearNamespace, for a uid whose data go, even one that other packages share.
    packages.changes.onRemoval(r -> {
      if (r.dataRemoved) clearNamespace(r.uid);
    });
  }

  private synchronized void clearNamespace(int uid) {
    if (entries.values().removeIf(e -> e.uid == uid)) save();
  }

  KeystoreService(File store) {
    this.store = store;
    load();
  }

  // --- IKeystoreService ----------------------------------------------------------------------

  /** The software KeyMint stands for the TEE; StrongBox does not exist. */
  public IKeystoreSecurityLevel getSecurityLevel(int securityLevel) {
    if (securityLevel == SECURITY_TEE || securityLevel == SECURITY_SOFTWARE) return level;
    throw error(HARDWARE_TYPE_UNAVAILABLE, "No KeyMint device of security level " + securityLevel);
  }

  public synchronized KeyEntryResponse getKeyEntry(KeyDescriptor key) {
    Entry e = resolve(key);
    KeyEntryResponse response = new KeyEntryResponse();
    response.iSecurityLevel = e.algorithm < 0 ? null : level;
    response.metadata = metadata(e);
    return response;
  }

  /**
   * updateSubcomponent: the certificate and chain of an existing entry are replaced; for an
   * alias without entry, a chain alone makes a certificate entry (setCertificateEntry).
   */
  public synchronized void updateSubcomponent(KeyDescriptor key, byte[] publicCert, byte[] certificateChain) {
    Entry e = find(key);
    if (e == null) {
      if (publicCert != null || certificateChain == null || key.domain != DOMAIN_APP || key.alias == null) {
        throw error(KEY_NOT_FOUND, "No key found");
      }
      e = new Entry();
      e.uid = namespace(key);
      e.alias = key.alias;
      e.creationTime = System.currentTimeMillis();
      put(e);
    }
    e.certificate = publicCert;
    e.certificateChain = certificateChain;
    e.modificationTime = System.currentTimeMillis();
    save();
  }

  public synchronized KeyDescriptor[] listEntries(int domain, long nspace) {
    return listEntriesBatched(domain, nspace, null);
  }

  /** The aliases of the namespace in order, those after startingPastAlias when given. */
  public synchronized KeyDescriptor[] listEntriesBatched(int domain, long nspace, String startingPastAlias) {
    int uid = listNamespace(domain, nspace);
    List<String> aliases = new ArrayList<>();
    for (Entry e : entries.values()) {
      if (e.uid == uid && (startingPastAlias == null || e.alias.compareTo(startingPastAlias) > 0)) aliases.add(e.alias);
    }
    java.util.Collections.sort(aliases);
    KeyDescriptor[] out = new KeyDescriptor[aliases.size()];
    for (int i = 0; i < out.length; i++) {
      out[i] = descriptor(DOMAIN_APP, uid, aliases.get(i));
    }
    return out;
  }

  public synchronized int getNumberOfEntries(int domain, long nspace) {
    int uid = listNamespace(domain, nspace);
    int n = 0;
    for (Entry e : entries.values()) if (e.uid == uid) n++;
    return n;
  }

  public synchronized void deleteKey(KeyDescriptor key) {
    Entry e = resolve(key);
    entries.remove(e.id);
    save();
  }

  // --- Namespaces ------------------------------------------------------------------------------

  /** The caller's namespace for Domain.APP (nspace -1, or its own uid). */
  private static int namespace(KeyDescriptor key) {
    int uid = Binder.getCallingUid();
    if (key == null || key.domain != DOMAIN_APP) throw error(PERMISSION_DENIED, "Domain not allowed");
    if (key.nspace != -1 && key.nspace != uid) throw error(PERMISSION_DENIED, "Namespace of another uid");
    return uid;
  }

  private static int listNamespace(int domain, long nspace) {
    KeyDescriptor d = descriptor(domain, nspace, null);
    return namespace(d);
  }

  /** The entry a descriptor names, or null (Domain.APP by alias, Domain.KEY_ID by id). */
  private Entry find(KeyDescriptor key) {
    if (key == null) throw error(INVALID_ARGUMENT, "No key descriptor");
    if (key.domain == DOMAIN_KEY_ID) {
      Entry e = entries.get(key.nspace);
      if (e != null && e.uid != Binder.getCallingUid()) throw error(PERMISSION_DENIED, "Key of another uid");
      return e;
    }
    int uid = namespace(key);
    if (key.alias == null) throw error(INVALID_ARGUMENT, "No alias");
    for (Entry e : entries.values()) {
      if (e.uid == uid && key.alias.equals(e.alias)) return e;
    }
    return null;
  }

  private Entry resolve(KeyDescriptor key) {
    Entry e = find(key);
    if (e == null) throw error(KEY_NOT_FOUND, "No key found");
    return e;
  }

  /** A new entry under its alias, replacing the one it had (keystore2 rebinds the alias). */
  private void put(Entry e) {
    entries.values().removeIf(old -> old.uid == e.uid && old.alias.equals(e.alias));
    e.id = nextId++;
    entries.put(e.id, e);
  }

  static KeyDescriptor descriptor(int domain, long nspace, String alias) {
    KeyDescriptor d = new KeyDescriptor();
    d.domain = domain;
    d.nspace = nspace;
    d.alias = alias;
    return d;
  }

  /** KeyMetadata: the key by its id, its authorizations, its certificates. */
  private static KeyMetadata metadata(Entry e) {
    KeyMetadata m = new KeyMetadata();
    m.key = descriptor(DOMAIN_KEY_ID, e.id, null);
    m.keySecurityLevel = SECURITY_SOFTWARE;
    List<Authorization> auths = new ArrayList<>();
    for (KeyParameter p : e.characteristics) auths.add(authorization(SECURITY_SOFTWARE, p));
    if (e.algorithm >= 0) {
      // What keystore2 enforces itself (store_new_key: its creation time, the user).
      auths.add(authorization(SECURITY_KEYSTORE, param(CREATION_DATETIME, KeyParameterValue.dateTime(e.creationTime))));
      auths.add(authorization(SECURITY_KEYSTORE, param(USER_ID, KeyParameterValue.integer(e.uid / 100000))));
    }
    m.authorizations = auths.toArray(new Authorization[0]);
    m.certificate = e.certificate;
    m.certificateChain = e.certificateChain;
    m.modificationTimeMs = e.modificationTime;
    return m;
  }

  private static Authorization authorization(int securityLevel, KeyParameter p) {
    Authorization a = new Authorization();
    a.securityLevel = securityLevel;
    a.keyParameter = p;
    return a;
  }

  static ServiceSpecificException error(int code, String message) {
    return new ServiceSpecificException(code, message);
  }

  // --- Key parameters ------------------------------------------------------------------------

  static KeyParameter param(int tag, KeyParameterValue value) {
    KeyParameter p = new KeyParameter();
    p.tag = tag;
    p.value = value;
    return p;
  }

  /** The union member of an enumerated tag (its type in KeyParameterValue). */
  static KeyParameterValue enumValue(int tag, int v) {
    switch (tag) {
      case PURPOSE: return KeyParameterValue.keyPurpose(v);
      case ALGORITHM: return KeyParameterValue.algorithm(v);
      case BLOCK_MODE: return KeyParameterValue.blockMode(v);
      case PADDING: return KeyParameterValue.paddingMode(v);
      case DIGEST: case RSA_OAEP_MGF_DIGEST: return KeyParameterValue.digest(v);
      case EC_CURVE: return KeyParameterValue.ecCurve(v);
      case ORIGIN: return KeyParameterValue.origin(v);
      case USER_AUTH_TYPE: return KeyParameterValue.hardwareAuthenticatorType(v);
      default: return KeyParameterValue.integer(v);
    }
  }

  static int enumOf(KeyParameter p) {
    switch (p.tag) {
      case PURPOSE: return p.value.getKeyPurpose();
      case ALGORITHM: return p.value.getAlgorithm();
      case BLOCK_MODE: return p.value.getBlockMode();
      case PADDING: return p.value.getPaddingMode();
      case DIGEST: case RSA_OAEP_MGF_DIGEST: return p.value.getDigest();
      case EC_CURVE: return p.value.getEcCurve();
      case ORIGIN: return p.value.getOrigin();
      case USER_AUTH_TYPE: return p.value.getHardwareAuthenticatorType();
      default: return p.value.getInteger();
    }
  }

  /** The numeric value of a parameter of any non-blob type (a boolean is 1). */
  static long number(KeyParameter p) {
    switch (p.tag & 0xF0000000) {
      case ENUM: case ENUM_REP: return enumOf(p);
      case UINT: case UINT_REP: return p.value.getInteger();
      case ULONG: case ULONG_REP: return p.value.getLongInteger();
      case DATE: return p.value.getDateTime();
      case BOOL: return p.value.getBoolValue() ? 1 : 0;
      default: throw error(KM_INVALID_ARGUMENT, "Not a number: tag " + Integer.toHexString(p.tag));
    }
  }

  static KeyParameter numberParam(int tag, long v) {
    switch (tag & 0xF0000000) {
      case ENUM: case ENUM_REP: return param(tag, enumValue(tag, (int) v));
      case UINT: case UINT_REP: return param(tag, KeyParameterValue.integer((int) v));
      case ULONG: case ULONG_REP: return param(tag, KeyParameterValue.longInteger(v));
      case DATE: return param(tag, KeyParameterValue.dateTime(v));
      case BOOL: return param(tag, KeyParameterValue.boolValue(true));
      default: throw new IllegalArgumentException("tag " + Integer.toHexString(tag));
    }
  }

  static boolean has(List<KeyParameter> params, int tag) {
    for (KeyParameter p : params) if (p.tag == tag) return true;
    return false;
  }

  static boolean hasValue(List<KeyParameter> params, int tag, long v) {
    for (KeyParameter p : params) if (p.tag == tag && number(p) == v) return true;
    return false;
  }

  static Long first(List<KeyParameter> params, int tag) {
    for (KeyParameter p : params) if (p.tag == tag) return number(p);
    return null;
  }

  static List<Long> all(List<KeyParameter> params, int tag) {
    List<Long> out = new ArrayList<>();
    for (KeyParameter p : params) if (p.tag == tag) out.add(number(p));
    return out;
  }

  static byte[] blob(List<KeyParameter> params, int tag) {
    for (KeyParameter p : params) if (p.tag == tag) return p.value.getBlob();
    return null;
  }

  private static void put(List<KeyParameter> params, int tag, long v) {
    if (!has(params, tag)) params.add(numberParam(tag, v));
  }

  /** Tags that only describe the request (certificate, attestation), never the key. */
  private static boolean requestOnly(int tag) {
    switch (tag) {
      case CERTIFICATE_SERIAL: case CERTIFICATE_SUBJECT: case CERTIFICATE_NOT_BEFORE: case CERTIFICATE_NOT_AFTER:
      case ATTESTATION_CHALLENGE: case ATTESTATION_APPLICATION_ID: case INCLUDE_UNIQUE_ID:
      case RESET_SINCE_ID_ROTATION: case CREATION_DATETIME: case ORIGIN: case APPLICATION_ID: case APPLICATION_DATA:
        return true;
      default:
        // The device identifiers of an ID attestation (ATTESTATION_ID_BRAND to _MEID...).
        return (tag & 0x0FFFFFFF) >= 710 && (tag & 0x0FFFFFFF) <= 720;
    }
  }

  // --- Generation and import -----------------------------------------------------------------

  /** IKeystoreSecurityLevel's generateKey and importKey: checks, material, certificate, storage. */
  synchronized KeyMetadata newKey(KeyDescriptor key, KeyDescriptor attestationKey, KeyParameter[] params,
      byte[] keyData) {
    if (key == null) throw error(INVALID_ARGUMENT, "No key descriptor");
    if (key.domain != DOMAIN_APP || key.alias == null) throw error(INVALID_ARGUMENT, "Keys are stored by alias");
    int uid = namespace(key);
    List<KeyParameter> request = params == null ? new ArrayList<>() : Arrays.asList(params);
    if (attestationKey != null || has(request, ATTESTATION_CHALLENGE)) {
      throw error(ATTESTATION_KEYS_NOT_PROVISIONED, "No attestation key is provisioned");
    }
    Long algorithm = first(request, ALGORITHM);
    if (algorithm == null) throw error(UNSUPPORTED_ALGORITHM, "No algorithm");
    Entry e = new Entry();
    e.uid = uid;
    e.alias = key.alias;
    e.algorithm = algorithm.intValue();
    for (KeyParameter p : request) if (!requestOnly(p.tag)) e.characteristics.add(p);
    boolean importing = keyData != null;
    try {
      switch (e.algorithm) {
        case AES: newSecret(e, importing ? keyData : null, new int[] {128, 192, 256}); break;
        case HMAC: newSecret(e, importing ? keyData : null, null); break;
        case EC: newEc(e, request, keyData); break;
        case RSA: newRsa(e, request, keyData); break;
        default: throw error(UNSUPPORTED_ALGORITHM, "Algorithm " + e.algorithm);
      }
    } catch (GeneralSecurityException ex) {
      throw error(importing ? KM_INVALID_ARGUMENT : UNKNOWN_ERROR, String.valueOf(ex));
    }
    e.characteristics.add(numberParam(ORIGIN, importing ? ORIGIN_IMPORTED : ORIGIN_GENERATED));
    e.creationTime = System.currentTimeMillis();
    e.modificationTime = e.creationTime;
    put(e);
    save();
    return metadata(e);
  }

  /** AES (sizes given) or HMAC (64 to 512 bits, one digest, a minimum MAC length). */
  private void newSecret(Entry e, byte[] data, int[] sizes) {
    List<KeyParameter> c = e.characteristics;
    Long size = first(c, KEY_SIZE);
    if (data != null) {
      if (size != null && size != data.length * 8L) throw error(IMPORT_PARAMETER_MISMATCH, "Key size");
      size = data.length * 8L;
      put(c, KEY_SIZE, size);
    }
    if (size == null) throw error(UNSUPPORTED_KEY_SIZE, "No key size");
    if (sizes != null) {
      boolean ok = false;
      for (int s : sizes) ok |= s == size;
      if (!ok) throw error(UNSUPPORTED_KEY_SIZE, "Key size " + size);
      if (hasValue(c, BLOCK_MODE, GCM)) {
        Long min = first(c, MIN_MAC_LENGTH);
        if (min == null) throw error(MISSING_MIN_MAC_LENGTH, "GCM needs a minimum MAC length");
        if (min < 96 || min > 128 || min % 8 != 0) throw error(UNSUPPORTED_MIN_MAC_LENGTH, "Minimum MAC length " + min);
      }
    } else {
      if (size < 64 || size > 512 || size % 8 != 0) throw error(UNSUPPORTED_KEY_SIZE, "Key size " + size);
      List<Long> digests = all(c, DIGEST);
      if (digests.size() != 1 || digests.get(0) == DIGEST_NONE || digests.get(0) == MD5) {
        throw error(UNSUPPORTED_DIGEST, "An HMAC key has one digest");
      }
      Long min = first(c, MIN_MAC_LENGTH);
      if (min == null) throw error(MISSING_MIN_MAC_LENGTH, "HMAC needs a minimum MAC length");
      if (min < 64 || min % 8 != 0 || min > digestBits(digests.get(0).intValue())) {
        throw error(UNSUPPORTED_MIN_MAC_LENGTH, "Minimum MAC length " + min);
      }
    }
    if (data == null) {
      data = new byte[(int) (size / 8)];
      random.nextBytes(data);
    }
    e.material = data;
  }

  private static final String[] CURVES = {"secp224r1", "secp256r1", "secp384r1", "secp521r1"};
  private static final int[] CURVE_BITS = {224, 256, 384, 521};

  private void newEc(Entry e, List<KeyParameter> request, byte[] data) throws GeneralSecurityException {
    List<KeyParameter> c = e.characteristics;
    Long curve = first(c, EC_CURVE);
    Long size = first(c, KEY_SIZE);
    KeyPair pair;
    if (data != null) {
      PrivateKey priv = KeyFactory.getInstance("EC", provider()).generatePrivate(new PKCS8EncodedKeySpec(data));
      ECParameterSpec spec = ((ECPrivateKey) priv).getParams();
      int bits = spec.getCurve().getField().getFieldSize();
      int found = -1;
      for (int i = 0; i < CURVE_BITS.length; i++) if (CURVE_BITS[i] == bits) found = i;
      if (found < 0) throw error(UNSUPPORTED_EC_CURVE, "Curve of " + bits + " bits");
      if ((curve != null && curve != found) || (size != null && size != bits)) {
        throw error(IMPORT_PARAMETER_MISMATCH, "Curve");
      }
      curve = (long) found;
      pair = new KeyPair(ecPublic((ECPrivateKey) priv), priv);
    } else {
      if (curve == null && size != null) {
        for (int i = 0; i < CURVE_BITS.length; i++) if (CURVE_BITS[i] == size) curve = (long) i;
      }
      if (curve == null || curve < 0 || curve >= CURVES.length) throw error(UNSUPPORTED_EC_CURVE, "Curve " + curve);
      if (size != null && size != CURVE_BITS[curve.intValue()]) throw error(UNSUPPORTED_KEY_SIZE, "Key size " + size);
      KeyPairGenerator g = KeyPairGenerator.getInstance("EC", provider());
      g.initialize(new ECGenParameterSpec(CURVES[curve.intValue()]), random);
      pair = g.generateKeyPair();
    }
    put(c, EC_CURVE, curve);
    put(c, KEY_SIZE, CURVE_BITS[curve.intValue()]);
    e.material = pair.getPrivate().getEncoded();
    e.certificate = certificate(e, request, pair, "SHA256withECDSA", EC_SHA256_OID, false);
  }

  private void newRsa(Entry e, List<KeyParameter> request, byte[] data) throws GeneralSecurityException {
    List<KeyParameter> c = e.characteristics;
    Long size = first(c, KEY_SIZE);
    Long exponent = first(c, RSA_PUBLIC_EXPONENT);
    KeyPair pair;
    if (data != null) {
      PrivateKey priv = KeyFactory.getInstance("RSA", provider()).generatePrivate(new PKCS8EncodedKeySpec(data));
      if (!(priv instanceof RSAPrivateCrtKey)) throw error(KM_INVALID_ARGUMENT, "RSA key without its CRT form");
      RSAPrivateCrtKey crt = (RSAPrivateCrtKey) priv;
      long bits = crt.getModulus().bitLength();
      if ((size != null && size != bits) || (exponent != null && !BigInteger.valueOf(exponent).equals(crt.getPublicExponent()))) {
        throw error(IMPORT_PARAMETER_MISMATCH, "RSA key size or exponent");
      }
      size = bits;
      exponent = crt.getPublicExponent().longValue();
      PublicKey pub = KeyFactory.getInstance("RSA", provider()).generatePublic(new RSAPublicKeySpec(crt.getModulus(), crt.getPublicExponent()));
      pair = new KeyPair(pub, priv);
    } else {
      if (size == null || size < 512 || size > 8192 || size % 8 != 0) throw error(UNSUPPORTED_KEY_SIZE, "Key size " + size);
      if (exponent == null) exponent = 65537L;
      KeyPairGenerator g = KeyPairGenerator.getInstance("RSA", provider());
      g.initialize(new RSAKeyGenParameterSpec(size.intValue(), BigInteger.valueOf(exponent)), random);
      pair = g.generateKeyPair();
    }
    put(c, KEY_SIZE, size);
    put(c, RSA_PUBLIC_EXPONENT, exponent);
    e.material = pair.getPrivate().getEncoded();
    e.certificate = certificate(e, request, pair, "SHA256withRSA", RSA_SHA256_OID, true);
  }

  /** The public point of an EC private key: d·G on its curve. */
  static PublicKey ecPublic(ECPrivateKey priv) throws GeneralSecurityException {
    ECParameterSpec spec = priv.getParams();
    BigInteger p = ((ECFieldFp) spec.getCurve().getField()).getP();
    BigInteger a = spec.getCurve().getA();
    BigInteger[] q = null;
    BigInteger[] g = {spec.getGenerator().getAffineX(), spec.getGenerator().getAffineY()};
    BigInteger d = priv.getS();
    for (int i = d.bitLength() - 1; i >= 0; i--) {
      q = ecAdd(q, q, p, a);
      if (d.testBit(i)) q = ecAdd(q, g, p, a);
    }
    if (q == null) throw new java.security.spec.InvalidKeySpecException("Private key is zero");
    return KeyFactory.getInstance("EC", provider()).generatePublic(new ECPublicKeySpec(new ECPoint(q[0], q[1]), spec));
  }

  /** Affine addition on y² = x³ + ax + b over F_p (null: the point at infinity). */
  private static BigInteger[] ecAdd(BigInteger[] s, BigInteger[] t, BigInteger p, BigInteger a) {
    if (s == null) return t;
    if (t == null) return s;
    BigInteger lambda;
    if (s[0].equals(t[0])) {
      if (!s[1].equals(t[1]) || s[1].signum() == 0) return null;
      lambda = s[0].pow(2).multiply(BigInteger.valueOf(3)).add(a).multiply(s[1].shiftLeft(1).modInverse(p)).mod(p);
    } else {
      lambda = t[1].subtract(s[1]).multiply(t[0].subtract(s[0]).modInverse(p)).mod(p);
    }
    BigInteger x = lambda.pow(2).subtract(s[0]).subtract(t[0]).mod(p);
    BigInteger y = lambda.multiply(s[0].subtract(x)).subtract(s[1]).mod(p);
    return new BigInteger[] {x, y};
  }

  // --- Certificates --------------------------------------------------------------------------

  /** ecdsa-with-SHA256 and sha256WithRSAEncryption (with its NULL parameters), DER. */
  private static final byte[] EC_SHA256_OID = Der.sequence(Der.oid(new int[] {1, 2, 840, 10045, 4, 3, 2}));
  private static final byte[] RSA_SHA256_OID = Der.sequence(Der.oid(new int[] {1, 2, 840, 113549, 1, 1, 11}), Der.NULL);

  /**
   * The key's X.509 certificate as KeyMint makes it without attestation: version 3, the
   * requested serial, subject (also the issuer) and validity, the key's public key; signed by the
   * key when it may sign, else with an empty signature.
   */
  private byte[] certificate(Entry e, List<KeyParameter> request, KeyPair pair, String signatureAlgorithm,
      byte[] signatureOid, boolean rsa) throws GeneralSecurityException {
    byte[] subject = blob(request, CERTIFICATE_SUBJECT);
    if (subject == null || subject.length == 0) {
      subject = new javax.security.auth.x500.X500Principal("CN=Android Keystore Key").getEncoded();
    }
    byte[] serialBytes = blob(request, CERTIFICATE_SERIAL);
    BigInteger serial = serialBytes == null || serialBytes.length == 0 ? BigInteger.ONE : new BigInteger(1, serialBytes);
    Long notBefore = first(request, CERTIFICATE_NOT_BEFORE);
    Long notAfter = first(request, CERTIFICATE_NOT_AFTER);
    byte[] tbs = Der.sequence(
        Der.tagged(0xA0, Der.integer(BigInteger.valueOf(2))),
        Der.integer(serial),
        signatureOid,
        subject,
        Der.sequence(Der.time(notBefore == null ? 0 : notBefore), Der.time(notAfter == null ? NOT_AFTER_DEFAULT : notAfter)),
        subject,
        pair.getPublic().getEncoded());
    byte[] signature = new byte[0];
    if (hasValue(e.characteristics, PURPOSE, SIGN)) {
      Signature s = Signature.getInstance(signatureAlgorithm, provider());
      s.initSign(pair.getPrivate());
      s.update(tbs);
      signature = s.sign();
    }
    return Der.sequence(tbs, signatureOid, Der.bitString(signature));
  }

  /** The few DER encodings a certificate needs. */
  static final class Der {
    static final byte[] NULL = {0x05, 0x00};

    static byte[] tagged(int tag, byte[]... parts) {
      ByteArrayOutputStream body = new ByteArrayOutputStream();
      for (byte[] p : parts) body.write(p, 0, p.length);
      byte[] content = body.toByteArray();
      ByteArrayOutputStream out = new ByteArrayOutputStream();
      out.write(tag);
      int n = content.length;
      if (n < 0x80) {
        out.write(n);
      } else {
        int bytes = n > 0xFFFFFF ? 4 : n > 0xFFFF ? 3 : n > 0xFF ? 2 : 1;
        out.write(0x80 | bytes);
        for (int i = bytes - 1; i >= 0; i--) out.write(n >>> (8 * i));
      }
      out.write(content, 0, n);
      return out.toByteArray();
    }

    static byte[] sequence(byte[]... parts) {
      return tagged(0x30, parts);
    }

    static byte[] integer(BigInteger v) {
      return tagged(0x02, v.toByteArray());
    }

    static byte[] bitString(byte[] bits) {
      byte[] content = new byte[bits.length + 1];  // no unused bits
      System.arraycopy(bits, 0, content, 1, bits.length);
      return tagged(0x03, content);
    }

    static byte[] oid(int[] arcs) {
      ByteArrayOutputStream out = new ByteArrayOutputStream();
      out.write(arcs[0] * 40 + arcs[1]);
      for (int i = 2; i < arcs.length; i++) {
        int v = arcs[i];
        int groups = 1;
        for (int t = v >>> 7; t != 0; t >>>= 7) groups++;
        for (int g = groups - 1; g >= 0; g--) out.write(((v >>> (7 * g)) & 0x7F) | (g > 0 ? 0x80 : 0));
      }
      return tagged(0x06, out.toByteArray());
    }

    /** UTCTime from 1950 to 2049, GeneralizedTime otherwise (RFC 5280, 4.1.2.5). */
    static byte[] time(long millis) {
      Calendar c = Calendar.getInstance(TimeZone.getTimeZone("UTC"));
      c.setTimeInMillis(millis);
      int year = c.get(Calendar.YEAR);
      boolean utc = year >= 1950 && year < 2050;
      String text = String.format(java.util.Locale.ROOT, utc ? "%02d%02d%02d%02d%02d%02dZ" : "%04d%02d%02d%02d%02d%02dZ",
          utc ? year % 100 : year, c.get(Calendar.MONTH) + 1, c.get(Calendar.DAY_OF_MONTH),
          c.get(Calendar.HOUR_OF_DAY), c.get(Calendar.MINUTE), c.get(Calendar.SECOND));
      return tagged(utc ? 0x17 : 0x18, text.getBytes(java.nio.charset.StandardCharsets.US_ASCII));
    }
  }

  // --- Operations ----------------------------------------------------------------------------

  /** Conscrypt, the platform's provider, for the software KeyMint's cryptography. */
  static Provider provider() {
    Provider p = Security.getProvider("AndroidOpenSSL");
    if (p == null) throw error(SYSTEM_ERROR, "No AndroidOpenSSL provider");
    return p;
  }

  static int digestBits(int digest) {
    switch (digest) {
      case MD5: return 128;
      case SHA1: return 160;
      case SHA_224: return 224;
      case SHA_256: return 256;
      case SHA_384: return 384;
      case SHA_512: return 512;
      default: return 0;
    }
  }

  static String digestName(int digest) {
    switch (digest) {
      case MD5: return "MD5";
      case SHA1: return "SHA1";
      case SHA_224: return "SHA224";
      case SHA_256: return "SHA256";
      case SHA_384: return "SHA384";
      case SHA_512: return "SHA512";
      default: return "NONE";
    }
  }

  /** The JCA name of a digest for OAEP and MGF1 ("SHA-256"). */
  static String mdName(int digest) {
    switch (digest) {
      case SHA1: return "SHA-1";
      case SHA_224: return "SHA-224";
      case SHA_256: return "SHA-256";
      case SHA_384: return "SHA-384";
      case SHA_512: return "SHA-512";
      default: throw error(UNSUPPORTED_DIGEST, "Digest " + digest);
    }
  }

  /** The single value of an operation parameter, checked against the key's authorizations. */
  private static int authorized(List<KeyParameter> op, List<KeyParameter> key, int tag, int missing, int incompatible) {
    Long v = first(op, tag);
    if (v == null) throw error(missing, "Missing tag " + Integer.toHexString(tag));
    if (!hasValue(key, tag, v)) throw error(incompatible, "Tag " + Integer.toHexString(tag) + " value " + v + " not authorized");
    return v.intValue();
  }

  /**
   * The verification of the person the key asks for (Enforcements.authorize_create): null when it asks for none, or when the
   * last one is recent enough; else the one this operation waits for before it takes any data.
   */
  private static DeviceCredential.Approval authorizeUser(List<KeyParameter> key) {
    List<Long> ids = all(key, USER_SECURE_ID);
    Long type = first(key, USER_AUTH_TYPE);
    if (ids.isEmpty() && type == null) return null;
    if (!ids.isEmpty() && has(key, NO_AUTH_REQUIRED)) throw error(INVALID_KEY_BLOB, "Both NO_AUTH_REQUIRED and USER_SECURE_ID");
    long id = DeviceCredential.secureUserId();
    if (ids.isEmpty() || type == null || id == 0 || !ids.contains(id) || (type & DeviceCredential.PASSWORD) == 0) {
      throw error(KEY_USER_NOT_AUTHENTICATED, "No authenticator of this device can unlock the key");
    }
    Long timeout = first(key, AUTH_TIMEOUT);
    if (timeout == null) return DeviceCredential.expect(id);
    long verified = DeviceCredential.lastVerified(id);
    if (verified < 0 || (android.os.SystemClock.elapsedRealtime() - verified) / 1000 > timeout) {
      throw error(KEY_USER_NOT_AUTHENTICATED, "No verification in the last " + timeout + " s");
    }
    return null;
  }

  /** createOperation: the key, its authorizations against the request, then the engine. */
  synchronized CreateOperationResponse begin(KeyDescriptor key, KeyParameter[] params) {
    Entry e = resolve(key);
    if (e.algorithm < 0) throw error(KEY_NOT_FOUND, "Certificate entry without key");
    List<KeyParameter> op = params == null ? new ArrayList<>() : Arrays.asList(params);
    List<KeyParameter> c = e.characteristics;
    Long purposeValue = first(op, PURPOSE);
    if (purposeValue == null) throw error(UNSUPPORTED_PURPOSE, "No purpose");
    int purpose = purposeValue.intValue();
    if (!hasValue(c, PURPOSE, purpose)) throw error(INCOMPATIBLE_PURPOSE, "Purpose " + purpose + " not authorized");
    long now = System.currentTimeMillis();
    Long active = first(c, ACTIVE_DATETIME);
    if (active != null && now < active) throw error(KEY_NOT_YET_VALID, "Key not yet valid");
    Long end = first(c, purpose == ENCRYPT || purpose == SIGN ? ORIGINATION_EXPIRE_DATETIME : USAGE_EXPIRE_DATETIME);
    if (end != null && now > end) throw error(KEY_EXPIRED, "Key expired");
    DeviceCredential.Approval approval = authorizeUser(c);
    List<KeyParameter> out = new ArrayList<>();
    Engine engine;
    try {
      switch (e.algorithm) {
        case AES: engine = aes(e, op, purpose, out); break;
        case HMAC: engine = hmac(e, op, purpose); break;
        case EC: engine = ec(e, op, purpose); break;
        case RSA: engine = rsa(e, op, purpose); break;
        default: throw error(UNSUPPORTED_ALGORITHM, "Algorithm " + e.algorithm);
      }
    } catch (GeneralSecurityException ex) {
      throw error(UNKNOWN_ERROR, String.valueOf(ex));
    }
    CreateOperationResponse response = new CreateOperationResponse();
    response.iOperation = new Operation(engine, approval);
    if (approval != null) {
      response.operationChallenge = new OperationChallenge();
      response.operationChallenge.challenge = approval.challenge;
    }
    response.parameters = new KeyParameters();
    response.parameters.keyParameter = out.toArray(new KeyParameter[0]);
    return response;
  }

  private Engine aes(Entry e, List<KeyParameter> op, int purpose, List<KeyParameter> out) throws GeneralSecurityException {
    List<KeyParameter> c = e.characteristics;
    if (purpose != ENCRYPT && purpose != DECRYPT) throw error(UNSUPPORTED_PURPOSE, "AES purpose " + purpose);
    int mode = authorized(op, c, BLOCK_MODE, UNSUPPORTED_BLOCK_MODE, INCOMPATIBLE_BLOCK_MODE);
    int padding = authorized(op, c, PADDING, UNSUPPORTED_PADDING_MODE, INCOMPATIBLE_PADDING_MODE);
    if (padding != PAD_NONE && padding != PKCS7) throw error(UNSUPPORTED_PADDING_MODE, "Padding " + padding);
    if ((mode == GCM || mode == CTR) && padding != PAD_NONE) throw error(INCOMPATIBLE_PADDING_MODE, "Padding with a stream mode");
    String name;
    switch (mode) {
      case ECB: name = "AES/ECB/"; break;
      case CBC: name = "AES/CBC/"; break;
      case CTR: name = "AES/CTR/"; break;
      case GCM: name = "AES/GCM/"; break;
      default: throw error(UNSUPPORTED_BLOCK_MODE, "Block mode " + mode);
    }
    name += padding == PKCS7 ? "PKCS5Padding" : "NoPadding";
    int macBits = 0;
    if (mode == GCM) {
      Long mac = first(op, MAC_LENGTH);
      if (mac == null) throw error(MISSING_MAC_LENGTH, "GCM needs a MAC length");
      if (mac % 8 != 0 || mac > 128 || mac < 96) throw error(UNSUPPORTED_MAC_LENGTH, "MAC length " + mac);
      Long min = first(c, MIN_MAC_LENGTH);
      if (min != null && mac < min) throw error(INVALID_MAC_LENGTH, "MAC length under the minimum");
      macBits = mac.intValue();
    }
    byte[] nonce = blob(op, NONCE);
    if (mode != ECB) {
      int nonceSize = mode == GCM ? 12 : 16;
      if (nonce != null) {
        if (purpose == ENCRYPT && !has(c, CALLER_NONCE)) throw error(CALLER_NONCE_PROHIBITED, "Caller nonce not authorized");
        if (nonce.length != nonceSize) throw error(INVALID_NONCE, "Nonce of " + nonce.length + " bytes");
      } else if (purpose == DECRYPT) {
        throw error(MISSING_NONCE, "Decryption needs the nonce");
      } else {
        nonce = new byte[nonceSize];
        random.nextBytes(nonce);
        out.add(param(NONCE, KeyParameterValue.blob(nonce)));
      }
    }
    Cipher cipher = Cipher.getInstance(name, provider());
    SecretKeySpec secret = new SecretKeySpec(e.material, "AES");
    int jcaMode = purpose == ENCRYPT ? Cipher.ENCRYPT_MODE : Cipher.DECRYPT_MODE;
    if (mode == ECB) cipher.init(jcaMode, secret);
    else if (mode == GCM) cipher.init(jcaMode, secret, new GCMParameterSpec(macBits, nonce));
    else cipher.init(jcaMode, secret, new IvParameterSpec(nonce));
    return new CipherEngine(cipher, mode == GCM);
  }

  private Engine hmac(Entry e, List<KeyParameter> op, int purpose) throws GeneralSecurityException {
    List<KeyParameter> c = e.characteristics;
    if (purpose != SIGN && purpose != VERIFY) throw error(UNSUPPORTED_PURPOSE, "HMAC purpose " + purpose);
    int digest = authorized(op, c, DIGEST, UNSUPPORTED_DIGEST, INCOMPATIBLE_DIGEST);
    int bits = digestBits(digest);
    long min = first(c, MIN_MAC_LENGTH) == null ? bits : first(c, MIN_MAC_LENGTH);
    int macBits = bits;
    if (purpose == SIGN) {
      Long mac = first(op, MAC_LENGTH);
      if (mac == null) throw error(MISSING_MAC_LENGTH, "HMAC signing needs a MAC length");
      if (mac % 8 != 0 || mac > bits) throw error(UNSUPPORTED_MAC_LENGTH, "MAC length " + mac);
      if (mac < min) throw error(INVALID_MAC_LENGTH, "MAC length under the minimum");
      macBits = mac.intValue();
    }
    Mac mac = Mac.getInstance("Hmac" + digestName(digest), provider());
    mac.init(new SecretKeySpec(e.material, "Hmac" + digestName(digest)));
    return new MacEngine(mac, purpose == SIGN, macBits / 8, (int) (min / 8));
  }

  private Engine ec(Entry e, List<KeyParameter> op, int purpose) throws GeneralSecurityException {
    List<KeyParameter> c = e.characteristics;
    PrivateKey priv = KeyFactory.getInstance("EC", provider()).generatePrivate(new PKCS8EncodedKeySpec(e.material));
    if (purpose == SIGN) {
      int digest = authorized(op, c, DIGEST, UNSUPPORTED_DIGEST, INCOMPATIBLE_DIGEST);
      Signature s = Signature.getInstance(digestName(digest) + "withECDSA", provider());
      s.initSign(priv);
      return new SignEngine(s);
    }
    if (purpose == AGREE_KEY) {
      KeyAgreement agreement = KeyAgreement.getInstance("ECDH", provider());
      agreement.init(priv);
      return new AgreeEngine(agreement);
    }
    // Public key operations run in the framework, never here (KeyMint: UNSUPPORTED_PURPOSE).
    throw error(UNSUPPORTED_PURPOSE, "EC purpose " + purpose);
  }

  private Engine rsa(Entry e, List<KeyParameter> op, int purpose) throws GeneralSecurityException {
    List<KeyParameter> c = e.characteristics;
    PrivateKey priv = KeyFactory.getInstance("RSA", provider()).generatePrivate(new PKCS8EncodedKeySpec(e.material));
    int padding = authorized(op, c, PADDING, UNSUPPORTED_PADDING_MODE, INCOMPATIBLE_PADDING_MODE);
    if (purpose == SIGN) {
      if (padding == PAD_NONE) {
        Cipher raw = Cipher.getInstance("RSA/ECB/NoPadding", provider());
        raw.init(Cipher.ENCRYPT_MODE, priv);
        return new CipherEngine(raw, false);
      }
      int digest = authorized(op, c, DIGEST, UNSUPPORTED_DIGEST, INCOMPATIBLE_DIGEST);
      String name;
      if (padding == RSA_PKCS1_SIGN) name = digestName(digest) + "withRSA";
      else if (padding == RSA_PSS && digest != DIGEST_NONE) name = digestName(digest) + "withRSA/PSS";
      else throw error(INCOMPATIBLE_PADDING_MODE, "Signing padding " + padding);
      Signature s = Signature.getInstance(name, provider());
      s.initSign(priv);
      return new SignEngine(s);
    }
    if (purpose == DECRYPT) {
      Cipher cipher;
      switch (padding) {
        case PAD_NONE:
          cipher = Cipher.getInstance("RSA/ECB/NoPadding", provider());
          cipher.init(Cipher.DECRYPT_MODE, priv);
          break;
        case RSA_PKCS1_ENCRYPT:
          cipher = Cipher.getInstance("RSA/ECB/PKCS1Padding", provider());
          cipher.init(Cipher.DECRYPT_MODE, priv);
          break;
        case RSA_OAEP: {
          int digest = authorized(op, c, DIGEST, UNSUPPORTED_DIGEST, INCOMPATIBLE_DIGEST);
          Long mgf = first(op, RSA_OAEP_MGF_DIGEST);
          int mgfDigest = mgf == null ? SHA1 : mgf.intValue();
          if (mgf != null && has(c, RSA_OAEP_MGF_DIGEST) && !hasValue(c, RSA_OAEP_MGF_DIGEST, mgfDigest)) {
            throw error(INCOMPATIBLE_DIGEST, "MGF digest not authorized");
          }
          cipher = Cipher.getInstance("RSA/ECB/OAEPPadding", provider());
          cipher.init(Cipher.DECRYPT_MODE, priv, new OAEPParameterSpec(mdName(digest), "MGF1",
              new MGF1ParameterSpec(mdName(mgfDigest)), PSource.PSpecified.DEFAULT));
          break;
        }
        default:
          throw error(INCOMPATIBLE_PADDING_MODE, "Decryption padding " + padding);
      }
      return new CipherEngine(cipher, false);
    }
    throw error(UNSUPPORTED_PURPOSE, "RSA purpose " + purpose);
  }

  /** The cryptography of one operation. */
  abstract static class Engine {
    void aad(byte[] data) {
      throw error(KM_INVALID_ARGUMENT, "Associated data outside GCM");
    }

    abstract byte[] update(byte[] input) throws GeneralSecurityException;

    abstract byte[] finish(byte[] input, byte[] signature) throws GeneralSecurityException;
  }

  static final class CipherEngine extends Engine {
    private final Cipher cipher;
    private final boolean aead;

    CipherEngine(Cipher cipher, boolean aead) {
      this.cipher = cipher;
      this.aead = aead;
    }

    @Override
    void aad(byte[] data) {
      if (!aead) super.aad(data);
      cipher.updateAAD(data);
    }

    @Override
    byte[] update(byte[] input) {
      byte[] out = input == null ? null : cipher.update(input);
      return out == null ? new byte[0] : out;
    }

    @Override
    byte[] finish(byte[] input, byte[] signature) throws GeneralSecurityException {
      byte[] out = input == null ? cipher.doFinal() : cipher.doFinal(input);
      return out == null ? new byte[0] : out;
    }
  }

  static final class MacEngine extends Engine {
    private final Mac mac;
    private final boolean sign;
    private final int length;
    private final int minLength;

    MacEngine(Mac mac, boolean sign, int length, int minLength) {
      this.mac = mac;
      this.sign = sign;
      this.length = length;
      this.minLength = minLength;
    }

    @Override
    byte[] update(byte[] input) {
      if (input != null) mac.update(input);
      return new byte[0];
    }

    @Override
    byte[] finish(byte[] input, byte[] signature) {
      if (input != null) mac.update(input);
      byte[] full = mac.doFinal();
      if (sign) return Arrays.copyOf(full, length);
      if (signature == null || signature.length < minLength || signature.length > full.length) {
        throw error(VERIFICATION_FAILED, "MAC of a wrong length");
      }
      if (!java.security.MessageDigest.isEqual(Arrays.copyOf(full, signature.length), signature)) {
        throw error(VERIFICATION_FAILED, "MAC mismatch");
      }
      return null;
    }
  }

  static final class SignEngine extends Engine {
    private final Signature signature;

    SignEngine(Signature signature) {
      this.signature = signature;
    }

    @Override
    byte[] update(byte[] input) throws GeneralSecurityException {
      if (input != null) signature.update(input);
      return new byte[0];
    }

    @Override
    byte[] finish(byte[] input, byte[] unused) throws GeneralSecurityException {
      if (input != null) signature.update(input);
      return signature.sign();
    }
  }

  /** ECDH: the peer's public key (X.509 SubjectPublicKeyInfo) comes with finish. */
  static final class AgreeEngine extends Engine {
    private final KeyAgreement agreement;

    AgreeEngine(KeyAgreement agreement) {
      this.agreement = agreement;
    }

    @Override
    byte[] update(byte[] input) {
      throw error(KM_INVALID_ARGUMENT, "Key agreement takes its input at finish");
    }

    @Override
    byte[] finish(byte[] input, byte[] signature) throws GeneralSecurityException {
      if (input == null) throw error(KM_INVALID_ARGUMENT, "No peer public key");
      PublicKey peer = KeyFactory.getInstance("EC", provider()).generatePublic(new X509EncodedKeySpec(input));
      agreement.doPhase(peer, true);
      return agreement.generateSecret();
    }
  }

  /** IKeystoreOperation: an engine until finish or abort, then an invalid handle. */
  static final class Operation extends IKeystoreOperation.Stub {
    private Engine engine;
    private final DeviceCredential.Approval approval;

    Operation(Engine engine, DeviceCredential.Approval approval) {
      this.engine = engine;
      this.approval = approval;
    }

    private Engine live() {
      if (engine == null) throw error(INVALID_OPERATION_HANDLE, "Operation finished");
      if (approval != null && !approval.isGiven()) throw error(KEY_USER_NOT_AUTHENTICATED, "The person was not verified for this operation");
      return engine;
    }

    public synchronized void updateAad(byte[] aadInput) {
      live().aad(aadInput);
    }

    public synchronized byte[] update(byte[] input) {
      try {
        return live().update(input);
      } catch (ServiceSpecificException e) {
        engine = null;
        throw e;
      } catch (GeneralSecurityException | RuntimeException e) {
        engine = null;
        throw error(KM_INVALID_ARGUMENT, String.valueOf(e));
      }
    }

    public synchronized byte[] finish(byte[] input, byte[] signature) {
      Engine e = live();
      engine = null;
      try {
        return e.finish(input, signature);
      } catch (AEADBadTagException ex) {
        throw error(VERIFICATION_FAILED, "GCM tag mismatch");
      } catch (IllegalBlockSizeException ex) {
        throw error(INVALID_INPUT_LENGTH, String.valueOf(ex));
      } catch (BadPaddingException ex) {
        throw error(KM_INVALID_ARGUMENT, String.valueOf(ex));
      } catch (GeneralSecurityException ex) {
        throw error(KM_INVALID_ARGUMENT, String.valueOf(ex));
      }
    }

    public synchronized void abort() {
      if (engine == null) throw error(INVALID_OPERATION_HANDLE, "Operation finished");
      engine = null;
      if (approval != null) approval.forget();
    }
  }

  /** IKeystoreSecurityLevel of the software KeyMint. */
  final class SecurityLevel extends IKeystoreSecurityLevel.Stub {
    public CreateOperationResponse createOperation(KeyDescriptor key, KeyParameter[] operationParameters, boolean forced) {
      return begin(key, operationParameters);
    }

    public KeyMetadata generateKey(KeyDescriptor key, KeyDescriptor attestationKey, KeyParameter[] params, int flags,
        byte[] entropy) {
      return newKey(key, attestationKey, params, null);
    }

    public KeyMetadata importKey(KeyDescriptor key, KeyDescriptor attestationKey, KeyParameter[] params, int flags,
        byte[] keyData) {
      if (keyData == null) throw error(INVALID_ARGUMENT, "No key data");
      return newKey(key, attestationKey, params, keyData);
    }

    public KeyMetadata importWrappedKey(KeyDescriptor key, KeyDescriptor wrappingKey, byte[] maskingKey,
        KeyParameter[] params, android.system.keystore2.AuthenticatorSpec[] authenticators) {
      throw error(UNIMPLEMENTED, "Wrapped key import is not supported");
    }

    public android.system.keystore2.EphemeralStorageKeyResponse convertStorageKeyToEphemeral(KeyDescriptor storageKey) {
      throw error(STORAGE_KEY_UNSUPPORTED, "No storage keys");
    }

    /** Keys of Domain.BLOB are never made here: nothing to delete. */
    public void deleteKey(KeyDescriptor key) {}
  }

  // --- Storage -------------------------------------------------------------------------------

  private static final int MAGIC = 0x41414b53;  // "AAKS"
  private static final int VERSION = 1;

  private void load() {
    if (!store.isFile()) return;
    try (DataInputStream in = new DataInputStream(new ByteArrayInputStream(Files.readAllBytes(store.toPath())))) {
      if (in.readInt() != MAGIC || in.readInt() != VERSION) throw new IOException("unknown format");
      nextId = in.readLong();
      for (int n = in.readInt(); n > 0; n--) {
        Entry e = new Entry();
        e.id = in.readLong();
        e.uid = in.readInt();
        e.alias = in.readUTF();
        e.algorithm = in.readInt();
        e.material = readBytes(in);
        e.certificate = readBytes(in);
        e.certificateChain = readBytes(in);
        e.creationTime = in.readLong();
        e.modificationTime = in.readLong();
        for (int k = in.readInt(); k > 0; k--) {
          int tag = in.readInt();
          int type = tag & 0xF0000000;
          if (type == BYTES || type == BIGNUM) e.characteristics.add(param(tag, KeyParameterValue.blob(readBytes(in))));
          else if (type == BOOL) e.characteristics.add(param(tag, KeyParameterValue.boolValue(in.readBoolean())));
          else e.characteristics.add(numberParam(tag, in.readLong()));
        }
        entries.put(e.id, e);
      }
    } catch (IOException | RuntimeException e) {
      System.err.println("W/keystore2: [AnyAndroid] magasin de clés illisible, ignoré : " + e);
      entries.clear();
    }
  }

  private void save() {
    ByteArrayOutputStream bytes = new ByteArrayOutputStream();
    try (DataOutputStream out = new DataOutputStream(bytes)) {
      out.writeInt(MAGIC);
      out.writeInt(VERSION);
      out.writeLong(nextId);
      out.writeInt(entries.size());
      for (Entry e : entries.values()) {
        out.writeLong(e.id);
        out.writeInt(e.uid);
        out.writeUTF(e.alias);
        out.writeInt(e.algorithm);
        writeBytes(out, e.material);
        writeBytes(out, e.certificate);
        writeBytes(out, e.certificateChain);
        out.writeLong(e.creationTime);
        out.writeLong(e.modificationTime);
        out.writeInt(e.characteristics.size());
        for (KeyParameter p : e.characteristics) {
          out.writeInt(p.tag);
          int type = p.tag & 0xF0000000;
          if (type == BYTES || type == BIGNUM) writeBytes(out, p.value.getBlob());
          else if (type == BOOL) out.writeBoolean(p.value.getBoolValue());
          else out.writeLong(number(p));
        }
      }
    } catch (IOException e) {
      throw error(SYSTEM_ERROR, "Key store not written: " + e);
    }
    File dir = store.getParentFile();
    if (dir != null) dir.mkdirs();
    File tmp = new File(store.getPath() + ".tmp");
    try (FileOutputStream out = new FileOutputStream(tmp)) {
      out.write(bytes.toByteArray());
      out.getFD().sync();
    } catch (IOException e) {
      throw error(SYSTEM_ERROR, "Key store not written: " + e);
    }
    if (!tmp.renameTo(store)) throw error(SYSTEM_ERROR, "Key store not replaced");
  }

  private static byte[] readBytes(DataInputStream in) throws IOException {
    int n = in.readInt();
    if (n < 0) return null;
    byte[] b = new byte[n];
    in.readFully(b);
    return b;
  }

  private static void writeBytes(DataOutputStream out, byte[] b) throws IOException {
    if (b == null) {
      out.writeInt(-1);
      return;
    }
    out.writeInt(b.length);
    out.write(b);
  }
}
