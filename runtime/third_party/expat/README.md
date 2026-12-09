# Expat

Analyseur XML en flux, appelé par les natives de `org.apache.harmony.xml.ExpatParser` et
`ExpatAttributes` de la libcore (`framework-bridge/libcore_expat.cpp`), comme `libjavacore`
appelle `libexpat` sur un téléphone. Il sert au SAX de `javax.xml.parsers.SAXParser`, à
`android.util.Xml.parse` et à `org.xml.sax` (`ExpatReader`).

- **Origine** : la copie d'Expat d'Android, <https://android.googlesource.com/platform/external/expat>,
  balise `android-17.0.0_r1`, soit Expat **2.7.1** (`METADATA` d'AOSP). L'archive du dépôt à
  cette balise a pour SHA-256
  `dec00587d6d3fea579a06f47c7e454ad11932e687e9aca3e925cea282e92054e`.
  Empreintes SHA-256 des sources compilées : `xmlparse.c`
  `633b272fa893dfbef539edbba35f1b11ecf09a13b89189105b0dfa6c7ecfc3bf`, `xmlrole.c`
  `71fb52aa302cf6f56e41943009965804f49ff2210d9bd15b258f70aaf70db772`, `xmltok.c`
  `5b16c671ccc42496374762768e4bf48f614aecfd2025a07925b8d94244aec645`.
- **Fichiers repris** : les sources et en-têtes de `expat/lib` nécessaires à ces trois fichiers,
  et le `expat_config.h` d'AOSP (un seul pour toutes les cibles, choisi selon `__BIONIC__`,
  `__GLIBC__`…). Ni la documentation (sous GFDL), ni les tests, ni `xmlwf`.
- **Licence** : MIT ([LICENSE](LICENSE), le `COPYING` d'Expat).
- **Revue** (CONTRIBUTING) : Expat est maintenu activement, fuzzé en continu (OSS-Fuzz) et suivi
  par AOSP (CPE NVD `cpe:/a:libexpat_project:libexpat:2.7.1`) ; c'est la version même
  qu'Android 17 charge dans `libjavacore`.
- **Modifications** : aucune.
- **Compilation** : bibliothèque statique `aa_expat`, avec les options de `libexpat` dans
  l'`Android.bp` d'AOSP (`HAVE_EXPAT_CONFIG_H`, `-include stdio.h`, `-fno-strict-aliasing`,
  `-UWIN32_LEAN_AND_MEAN`), plus `XML_STATIC` (pas d'importation de DLL). Sous Windows,
  l'entropie de la graine des tables de hachage vient de `rand_s`, comme pour la version
  Windows d'AOSP.

Pour mettre à jour : reprendre `expat/lib` et `expat_config.h` d'une nouvelle balise d'AOSP,
mettre à jour ce fichier (version, empreintes) et relancer les tests e2e qui analysent du XML
(`host-libcore`).
