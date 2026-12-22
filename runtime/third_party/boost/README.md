# Boost (en-têtes)

Les seuls en-têtes de Boost que [dynarmic](../dynarmic/README.aa.md) inclut (`boost/icl`,
`boost/variant` et leurs dépendances), pour l'option CMake `AA_ARM64` ; aucune bibliothèque
compilée.

- **Origine** : Boost **1.92.0**, paquet MSYS2 `mingw-w64-ucrt-x86_64-boost-1.92.0-4`
  (`include/boost`), **sans modification**. Licence Boost 1.0 : [LICENSE_1_0.txt](LICENSE_1_0.txt).
- **Choix des fichiers** : les 761 en-têtes que la compilation de dynarmic lit réellement (liste
  tirée des dépendances de Ninja, `ninja -t deps`), dans `include/boost`.
