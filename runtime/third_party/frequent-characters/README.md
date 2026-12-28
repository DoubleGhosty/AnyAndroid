# Caractères fréquents du chinois, du japonais et du coréen

Quatre tables de 512 caractères (chinois simplifié et traditionnel, japonais, coréen) et la part d'un texte
qu'elles couvrent. `runtime/framework-bridge/media_tag_encoding.cpp` s'en sert, comme Android, pour deviner
l'encodage des étiquettes d'un vieux fichier de musique.

- **Origine** : `platform/frameworks/av`, <https://android.googlesource.com/platform/frameworks/av>, balise
  `android-17.0.0_r1`, `media/libmedia/include/media/CharacterEncodingDetectorTables.h` (SHA-256
  `2f8f5c71aa3419352fdaf9b9da3b7f261be852ed38e2e3d7849ab842e2e65cbc`). Licence Apache 2.0 : [NOTICE](NOTICE).
- **Modifié** : mêmes nombres, même ordre ; les commentaires (chaque caractère et son rang) sont retirés, les tables
  sont des `std::array` et portent leur part.
