# conscrypt (JNI)

Le code natif de conscrypt, `libjavacrypto` sur un téléphone : les natives de
`com.android.org.conscrypt.NativeCrypto`, enregistrées par son `JNI_OnLoad` quand la classe charge
`javacrypto` (`System.loadLibrary`, appel intercepté par `Runtime.nativeLoad` du pont). La partie
Java est celle de l'APEX `com.android.conscrypt` de l'image système.

- **Origine** : <https://android.googlesource.com/platform/external/conscrypt>, balise
  `android-17.0.0_r1` : `common/src/jni/main/cpp/conscrypt` (dans `src/`) et
  `common/src/jni/main/include/conscrypt` (dans `include/`). Licence Apache 2.0 : [LICENSE](LICENSE),
  [NOTICE](NOTICE). `nativehelper/` : la partie « en-têtes seuls » de libnativehelper
  (<https://android.googlesource.com/platform/libnativehelper>, `header_only_include`, même balise,
  Apache 2.0).
- **Sources** : **sans modification**. Empreinte SHA-256 de `src/native_crypto.cc` :
  `e5e632816489549d25d4028b323d765ee18b210a949596cd85984ae5db4e9c2e`.
- **Compilation** ([CMakeLists.txt](CMakeLists.txt)) : comme `libjavacrypto` (`Android.bp`) :
  `JNI_JARJAR_PREFIX=com/android/`, `ANDROID` défini, sur [BoringSSL](../boringssl/README.md).
  `jniutil.cc` et `native_crypto.cc` sont compilés depuis des copies produites à la configuration,
  avec quatre remplacements vérifiés (chacun doit figurer une seule fois) :
  - `jniGetFDFromFileDescriptor` renvoie le socket Windows du descripteur du moteur
    (`aa_conscrypt_socket`, `libcore_net.cpp`) : `ConscryptFileDescriptorSocket` le passe à
    `SSL_set_fd`, `ioctlsocket` et `WSAEventSelect` ;
  - chaque native est enregistrée par un trampoline `JNI_ABI` (`compat/aa_jni_trampoline.h`) : le
    moteur appelle les natives avec la convention System V des bibliothèques ELF d'Android, le
    code compilé pour Windows suit la sienne ;
  - l'APEX de l'image est une version Mainline postérieure à la balise : son
    `SSLHandshakeCallbacks.serverCertificateRequested` reçoit les algorithmes de signature du
    pair (`int[]`), passés comme le fait conscrypt en amont (google/conscrypt `220e4a26`,
    `SSL_get0_peer_verify_algorithms`) ;
  - les trois natives TLS Channel ID, retirées de cet APEX, ne sont pas enregistrées
    (`RegisterNatives` échoue sur une méthode que la classe ne déclare pas).
  Toutes les autres signatures enregistrées sont celles que déclare l'APEX (vérifié un par un).
- **compat/** (écrit pour AnyAndroid) : `jni.h` (la JNI du moteur, `dex-engine/jni.h`),
  `log/log.h` et `android/log.h` (les `ALOG` de conscrypt écrits sur la sortie d'erreur comme
  logcat les affiche), `aa_jni_trampoline.h` (inclus avant chaque source ; il fait aussi définir
  `ssize_t` par conscrypt seul).
