# Le résolveur DNS de bionic

Les fonctions `res_*`, `ns_*`, `dn_*`, `getservbyname`… que `libc.so` exporte aux applications : requêtes DNS
composées, envoyées et analysées. Appelé par `runtime/bionic/resolver.cpp`.

- **Origine** : `platform/bionic`, <https://android.googlesource.com/platform/bionic>, balise
  `android-17.0.0_r1` : le résolveur de BIND 8 (ISC) repris par NetBSD puis par Android, et deux fichiers
  d'OpenBSD. Licences ISC et BSD : [NOTICE](NOTICE).
- **Sources** : 43 fichiers **sans modification** (empreintes ci-dessous). `getaddrinfo.c`, `gethnamaddr.c`,
  `sethostent.c` et `getnameinfo.c` n'y sont pas : la résolution des noms passe, comme sur un téléphone, par
  le système (`runtime/bionic/net.cpp`, `netdb.cpp`).
- **compat/** (écrit pour AnyAndroid) : `aa_host.h`, inclus avant chaque source, donne ce que MinGW n'a pas
  (constantes, structures et `errno` de Linux) et mène les sockets, les flux et l'environnement à ceux de
  l'application (`aa_dns_*`) ; les autres en-têtes n'existent que pour être trouvés. `exports.cpp` est la table
  des fonctions exportées, dans la convention d'appel de l'application.
- **Compilation** : `-DANDROID_CHANGES -DINET6`, comme `Android.bp`, sans les avertissements du projet ; `-ftrivial-auto-var-init=zero`, comme tout
  Android 17 (`build/soong`), dont `res_nsend` dépend : sans lui, son attente a une durée quelconque.

Empreintes SHA-256 :

- `nameser/` (`libc/dns/nameser`) : `ns_name.c` `ff0e3bf977cd2c7a4ced96b6577ace4b92d82739ba39eaf42cdb4051358eb4f6`, `ns_netint.c` `0c7bde1b345c4f9424e66d4dc54c4c641601d24fd31f880c8f7551450720bac3`, `ns_parse.c` `88b998b36cee62458e54bb7582d2d0c9100db2102d3829f156a3f834125f8dc3`, `ns_print.c` `404c2a2fbeb7ffa13a24bf60f9e931a46e1242c4a10247ed5c4a573907887007`, `ns_samedomain.c` `543ab9bfb87c5beb842c9ebb9b53f3d1bf69f96ec66c4de8d967f37f2bb400c8`, `ns_ttl.c` `aef01680be9da85614fbd7d7363390c7875fd49a1891ac797e79e8a4c049cfde`.
- `resolv/` (`libc/dns/resolv`) : `herror.c` `811e4c6697c3cc0ba5e65cbeca3b558525173dfb9bcbf422d43f29e3d922c899`, `res_cache.c` `6b88edb1993aac11aeb1540b6c01af9a1fb912482635d7376c2e6c5c2b14d4e4`, `res_comp.c` `1543238354552f004212f7da78871f1b87e9afffa1411ccea8477f3302f5c40d`, `res_data.cpp` `0fe009884b0b3f79528ac0bfc10c6f05bca872eee51923cd05eb4845e6fa0dce`, `res_debug.c` `119001e685b6d8aa0009ccbc7af223410fce6cd558e249203672ec9969409951`, `res_debug.h` `b42535739d21d37e8d3bfac6df278c73cff8af8338085cd5ff7a65d5e0d47aab`, `res_init.c` `cf9012e6c7e3a94150909d9a0b6946c22666f999830010a9b20f5dfcc96a54f8`, `res_mkquery.c` `6c77a1499e07f9a5d7aa876c672a766f346b56ccc3c0783933cb636781bb0c9e`, `res_private.h` `2c5460348c7d9e820b93e174e34e620184eea08bb8a1f201025d8ac33ae2d731`, `res_query.c` `7702ee25e43ba0614eb085ab5ccd27670dd36324e9f73d85ea0dc7b9f390eb63`, `res_send.c` `15d01f663d751ee365bf3eb7b5d96952b7b5e504018dde929a41b8d95f498734`, `res_state.c` `79af4265a86ba6881e25130aea18949c8906a651d69c59fabea4707cfd6e6a54`, `res_stats.c` `5e3b74c3680219a7004ef5f6a507e64c19d0b50948a0132ff74dc047eb581127`.
- `net/` (`libc/dns/net`) : `getservent.c` `d4156dec34fdebb4ab7e3c05ce1c859f128c276e83d60fcd938ff1b72fb4d4dd`, `services.h` `a45600bebd2e5effb67b0ab8516b2bfc7472b3e129fa84a8c81ecab23a6eb0e0`.
- `isc/` (`libc/upstream-netbsd/lib/libc/isc`, et `…/libc/inet` pour `nsap_addr.c`) : `ev_streams.c` `3d447803e6beab0ccdcb22ead03e1341c4dc60d03c41356ba58a45196a9cfc32`, `ev_timers.c` `07ae9070eb14b22a503b7d6aa9f6ea8168a08a2336b9be63c6f72e26c4a0ff71`, `eventlib_p.h` `1955fcc36bf275d67d2274d5c75017d730f4079c7c9effede60b93cbdbcf7008`, `nsap_addr.c` `54689a5e278f1fe91965de73f63a3737e1b6253da79dc5265e9cc94c557210e5`.
- `openbsd/` (`libc/upstream-openbsd/lib/libc/net`) : `base64.c` `94c290faba5d7c84a2368e4871c0f76081524b0fd8fbd012e64ca381f61b54b0`, `res_random.c` `2c7d77e116bcbe3ebb353afc17eb2290694f2406bdec2362bace8ecee6a2e5b9`.
- `include/` (`libc/dns/include`, et `libc/include` pour `netdb.h` et `resolv.h`) : `netdb.h` `2e7d491c9abedd528d8d47f361f3ab7c03f9e8f75f8042ca84c53b56578561dd`, `resolv.h` `00640b247fd5601a8a836b70a4818cb8f07759354edc7d69996d63a1b2b308c1`, `resolv_cache.h` `447d9a38f181d22a1760cd9af594acb1490a97e6e7dd41b0a8f5d139435e07f3`, `resolv_netid.h` `c0f30939e5768d2ad7324980614b8f92784a69f40baf9b0e9f10369a2b049866`, `resolv_params.h` `40862a7bf00c85bce002bc22ec46a14661cec895fb6f82be1c8240adf13406d0`, `resolv_private.h` `af27fd6b715acdebce6aa7cdc7b640cd3d638cbfeb8f112610a71a3d6e594485`, `resolv_static.h` `01833bc076f634df591fd58cef81f307c03d08db48205d7b19a55f62a4084dce`, `resolv_stats.h` `7ed42b9857769e9036e216e459182be6f72c72ba0e211ba93a8e2eb20e37d60c`.
- `include/arpa/` (`libc/include/arpa`) : `nameser.h` `1d597a055e032b3c7790b66d2acbdb03b2a65401cef3a824b5c095ddda61d306`, `nameser_compat.h` `58991f07b74570fc4e5703a1b0745192f673c15848611ba095e332e0050b9d08`.
- `include/isc/` (`libc/upstream-netbsd/lib/libc/include/isc`) : `assertions.h` `3585e0cf0a7b98a93d46ac84fd532b4481e647c8bc80ba29c39a34606e743493`, `dst.h` `4b503a562a2158a797788f22d91cd3772c306dffbdcc9ca5441533cc0ebd6da0`, `eventlib.h` `68c1db3a132fb1acd736750cff6a67c8768223495b10b73e3107af480e35980a`, `heap.h` `6b1d83bc7f151af335e4de71088f1e08649ef86451809c0d43454b6766775715`, `list.h` `800bdeaf72075b96dc4a74712819f7edcc8dfa235021b26234d94728a1eca792`, `memcluster.h` `3782405c69571aae95ca48842f79ac9c8e7dee81b922ff444c2a06cd531955a0`.
