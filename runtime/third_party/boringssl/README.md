# BoringSSL

Bibliothèque cryptographique et TLS d'Android (`libcrypto` et `libssl`), sous la JNI de conscrypt
([../conscrypt](../conscrypt/README.md)) comme sur un téléphone : `MessageDigest`, `Mac`, `Cipher`,
`Signature`, `KeyAgreement`, `SecureRandom`, X.509 et TLS (`SSLEngine`, `SSLSocket`, HTTPS).

- **Origine** : la copie d'Android, <https://android.googlesource.com/platform/external/boringssl>,
  balise `android-17.0.0_r1` (révision amont `d32c35e573fc9c8dbe0436805cd557065892de4c`,
  [BORINGSSL_REVISION](BORINGSSL_REVISION)). Licences Apache 2.0, OpenSSL et ISC :
  [LICENSE](LICENSE), [NOTICE](NOTICE).
- **Sources** : `src/crypto`, `src/ssl`, `src/include`, `src/gen` et `src/third_party` utiles à ces
  deux bibliothèques, **sans modification** (ni tests, ni outils, ni assembleur). Empreintes
  SHA-256 (extrait) : `src/crypto/fipsmodule/bcm.cc`
  `d6834f4d0b83a3c9f294f2118b5998de4104213638eb3de2c0c0c833d88a6fe7`,
  `src/ssl/handshake_server.cc` `e08e45e3b9120c3d86e31d5196edb34b9816816ca176c480fd84ff882ec93cfd`.
- **Compilation** : [sources.cmake](sources.cmake) reprend les listes `crypto` et `ssl`
  d'`android-sources.cmake` ; `OPENSSL_NO_ASM` (C seulement), `OPENSSL_SMALL`,
  `BORINGSSL_ANDROID_SYSTEM` comme la plateforme, sans les avertissements du projet ;
  `WIN32_LEAN_AND_MEAN` évite le conflit de `X509_NAME` avec `wincrypt.h`.
- **Écart connu** : sans assembleur, BoringSSL ne voit pas les instructions AES du processeur et
  préfère ChaCha20-Poly1305 en TLS, là où un téléphone (ARMv8 AES, AES-NI) négocie
  `TLS_AES_128_GCM_SHA256`. Les résultats des calculs sont les mêmes.
