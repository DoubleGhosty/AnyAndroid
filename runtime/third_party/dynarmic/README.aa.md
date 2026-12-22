# dynarmic

Traducteur dynamique AArch64 → x86-64 en mode utilisateur, qui exécute le code des bibliothèques
natives `lib/arm64-v8a` des applications ([ADR-013](../../../docs/adr/ADR-013-bibliotheques-arm64.md),
`runtime/arm64`). Construit seulement avec l'option CMake `AA_ARM64` (interface A64 seule).

- **Origine** : <https://github.com/azahar-emu/dynarmic>, commit
  `a46601580d5512d324104f985b5f0209dc980ddc` (26 septembre 2026, version 6.7.0). Licence 0BSD :
  [LICENSE.txt](LICENSE.txt).
- **Repris** : `CMakeLists.txt`, `CMakeModules/`, `src/`, `externals/CMakeLists.txt`, **sans
  modification** ; ni tests, ni documentation, ni `externals/` inutilisés pour un hôte x86-64
  (biscuit, catch, oaknut).
- **Dépendances** (sous-modules au même commit, sans leurs tests, exemples ni documentation) :
  - `externals/fmt` : fmt `7b273fbb541c7c9058800bc613f4291274b2d26e` (MIT) ;
  - `externals/mcl` : mcl 0.1.14, `5fc4beaf331037649b10625736b41365defb4f50` (0BSD) ;
  - `externals/robin-map` : tsl-robin-map `054ec5ad67440fcd65e0497e5a27ef31f53fcc7f` (MIT) ;
  - `externals/xbyak` : xbyak `8c0098b69f95d02dea47efcdd42ab5aa2d03c72d` (BSD-3) ;
  - `externals/zycore` : Zycore `0b2432ced0884fd152b471d97ecf0258ff4d859f` (MIT) ;
  - `externals/zydis` : Zydis `bffbb610cfea643b98e87658b9058382f7522807` (MIT).
  Chacune garde son fichier de licence. Les en-têtes de Boost que dynarmic inclut sont dans
  [../boost](../boost/README.md).
