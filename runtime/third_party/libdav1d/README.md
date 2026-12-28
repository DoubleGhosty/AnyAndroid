# dav1d

Décodeur AV1, appelé par `c2.android.av1-dav1d.decoder` (`framework-bridge/media_dav1d_decoder.cpp`) comme
`C2SoftDav1dDec` appelle `libdav1d` sur un téléphone.

- **Origine** : la copie de dav1d d'Android, <https://android.googlesource.com/platform/external/libdav1d>,
  balise `android-17.0.0_r1` (dav1d 1.5.3, révision amont `b546257f770768b2c88258c533da38b91a06f737`, d'après
  [METADATA](METADATA)). Licence BSD à deux clauses (VideoLAN et les auteurs de dav1d) : [COPYING](COPYING) et
  [LICENSE](LICENSE), le même texte (pas de `NOTICE` dans ce dépôt).
- **Fichiers pris** : 38 sources C de l'`Android.bp` et les en-têtes qu'elles incluent, **sans modification**.
  `src/win32/thread.c`, qu'Android n'emploie pas, est ajouté (les fils de Windows) ; `src/x86/cpu.c` est laissé : ses
  fonctions sont en assembleur. Empreintes SHA-256 de chaque fichier : [SHA256SUMS](SHA256SUMS).
- **Compilation** : la configuration d'Android pour x86_64 (`config/x86_64`), où `HAVE_ASM` vaut 0 : le C seul, comme
  sur un téléphone ou un émulateur x86_64. Les `*_tmpl.c` sont compilés deux fois (`BITDEPTH=8` et `16`). `-O3
  -ffast-math`, sans les avertissements du projet.
