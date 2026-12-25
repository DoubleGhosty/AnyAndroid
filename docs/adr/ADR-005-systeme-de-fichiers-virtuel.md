# ADR-005 — Système de fichiers virtuel du processus Android

- **Statut** : accepté et livré le 2026-10-10 (suite de G2, ADR-004).
- **Contexte** : la libcore d'AOSP accède aux fichiers par les natives de `libcore.io.Linux`
  (`open`, `read`, `stat`…) et de `java.io.UnixFileSystem`. Une application et, plus tard, le
  framework (G3) lisent `/system`, `/apex/*` et écrivent dans `/data/data/<paquet>`. Le modèle de
  menace interdisait jusqu'ici tout accès aux fichiers (M7).

## Décision

Le processus émulé voit une **arborescence Android virtuelle** (`runtime/vfs`), jamais un chemin de
l'hôte. Elle est assemblée de montages, choisis par préfixe le plus long :

| Chemin Android | Source | Accès |
|---|---|---|
| `/` | image système (*system-as-root*) lue directement (ext4/EROFS), ou à défaut la libcore extraite | lecture seule |
| `/apex/<module>` | APEX de `/system/apex` ouverts à la demande, lus sur place ; `.capex` décompressés gardés sur l'hôte (voir plus bas) | lecture seule |
| `/data/data/<paquet>`, `/data/user/0/<paquet>` | `<données>/<paquet>/data` | lecture/écriture |
| `/data/user_de/0/<paquet>` | `<données>/<paquet>/data_de` | lecture/écriture |
| `/data/local/tmp` | `<données>/<paquet>/tmp` | lecture/écriture |
| `/data/system` | `<données>/<paquet>/system` (état des services système locaux : réglages) | lecture/écriture |
| `/sdcard`, `/storage/emulated/0` | `<données>/sdcard`, commun à tout l'appareil (voir plus bas) | lecture/écriture |
| `/dev` | `null`, `zero`, `random`, `urandom` (générateur cryptographique du système) | émulé |

`<données>` est donné par `--data-dir`, sinon le dossier `appdata` voisin de la libcore extraite
(`D:\AnyAndroid\donnees\appdata` sur le poste de développement). `--system-image` sert la base
depuis l'image système ; sans lui, la libcore extraite (`image bootclasspath`) sert de racine.

**Modules décompressés** (24 décembre 2026). Comme apexd dans `/data/apex/decompressed`, l'`original_apex`
de chaque `.capex` est gardé d'un lancement à l'autre (`image::ApexCache`), dans `--apex-cache`, par
défaut `%LOCALAPPDATA%\AnyAndroid\apex` (`none` : rien n'est gardé). Hors de `--data-dir` : c'est un
dérivé de l'image, commun à tous les appareils lancés avec elle.

- Un sous-dossier par image, nommé d'après le condensé de son chemin, de sa taille et de sa date : une
  image non fiable ne peut pas fournir un module à une autre, même en copiant ses noms, versions et CRC.
- La taille et le CRC-32 annoncés par le `.capex` sont vérifiés sur tout le fichier, comme le faisait la
  décompression : un module tronqué ou abîmé est refait. Une fois vérifié, sa taille et sa date sont notées
  à côté de lui (`<module>.apex.ok`) ; le CRC-32 n'est recalculé que si l'une d'elles a changé. Relire tous
  les modules à chaque processus prenait un dixième du démarrage. Ce que cela ne voit plus : un fichier
  abîmé sans que sa date change (disque défaillant) ; supprimer les `.ok` ou le dossier refait tout vérifier.
- Écriture sous un nom temporaire puis renommage : les processus qui démarrent ensemble voient un module
  entier ou rien. Tout échec (disque plein, dossier interdit) laisse le module en mémoire, comme avant.
- Place : 431 Mo pour les 28 modules que DeskClock ouvre dans l'image GSI. Une image inutilisée depuis
  30 jours quitte le cache quand une nouvelle y entre.

**Stockage partagé** (25 décembre 2026). `/sdcard` était un dossier par application ; une photo prise par
l'une n'existait pas pour les autres, et MediaStore n'avait rien à analyser. C'est maintenant un dossier
par appareil, comme `/data/media/0` :

- une application ne voit pas `Android/data/<autre paquet>` ni `Android/obb/<autre paquet>` : ces noms
  n'existent pas pour elle (`AppStoragePolicy`), comme derrière le FUSE d'Android. Les paquets de média et de
  stockage externe voient tout ;
- le contenu de l'ancien `<données>/<paquet>/sdcard` est versé dans le dossier commun au premier lancement ;
  un fichier déjà présent n'est jamais remplacé ;
- le reste du stockage cloisonné n'est pas appliqué : une application peut lire par son chemin le fichier d'une
  autre, là où MediaProvider refuserait sans permission.

Règles :

- **Chemins** normalisés lexicalement (`.`, `..`, `//`) avant toute résolution : `..` ne remonte
  jamais au-dessus de la racine virtuelle. Longueur et noms bornés (4 096, 255), NUL refusé.
- **Liens symboliques** résolus au niveau du VFS (40 niveaux au plus), donc ils peuvent traverser
  les montages (`/sdcard` de l'image vers le bac à sable). L'application ne peut pas en créer
  (`symlink`, `link` : `EPERM`).
- **Bac à sable hôte** : les noms Linux interdits sous Windows (`:`, `?`, `*`, noms réservés comme
  `CON` ou `NUL`, point ou espace final, `%`) sont encodés `%XX` de façon réversible ; tout point
  d'analyse de l'hôte (lien, jonction) est refusé (`EACCES`), jamais traversé. Les fichiers sont
  ouverts avec `FILE_FLAG_OPEN_REPARSE_POINT`.
- **Suppression et renommage à la Linux** : `unlink` et `rename` d'un fichier encore ouvert
  libèrent ou remplacent le nom tout de suite, et les descripteurs ouverts gardent le fichier
  qu'ils avaient (SQLite, `AtomicFile`, `SharedPreferences` en dépendent). Par défaut, Windows
  laisse le nom pris (« suppression en attente ») jusqu'à la dernière fermeture. Le bac à sable
  utilise la sémantique POSIX de NTFS (`FileDispositionInfoEx`, `FileRenameInfoEx`, Windows 10
  1709 et suivants) ; à défaut (FAT, systèmes plus anciens, wine 9), le fichier part d'abord sous
  un nom unique dans un répertoire caché de la zone (`%%corbeille`, nom qu'aucun nom encodé ne
  peut produire), puis il est supprimé à sa dernière fermeture. `rename` suit aussi les autres
  règles de Linux : un répertoire vide est remplacé, `EISDIR`/`ENOTDIR`/`ENOTEMPTY`, `EINVAL` vers
  son propre sous-répertoire, et un simple changement de casse n'est pas pris pour un remplacement.
- **Erreurs** : valeurs `errno` Linux, converties en `android.system.ErrnoException` ; un nom de
  l'hôte n'apparaît jamais dans un message.
- **Descripteurs** : 0 à 2 sont les flux standard de l'hôte ; les autres (à partir de 3, 1 024 au
  plus) sont des descripteurs du VFS. Le parent d'un point de montage existe virtuellement
  (`/data/local` pour `/data/local/tmp`).

Natives couvertes : `open`, `close`, `read`/`readNoThrow`/`pread`, `write`/`pwrite`, `lseek`,
`fstat`/`stat`/`lstat`, `access`, `mkdir`, `unlink`/`remove`/`rename`, `readlink`, `realpath`,
`fsync`/`fdatasync`, `ftruncate`, `posix_fallocate`, `statvfs`/`fstatvfs`, `fcntl` (lecture des
drapeaux), attributs étendus (aucun), droits et propriétaires (sans effet) ; `UnixFileSystem`
(`java.io.File`) ; `FileInputStream` (`available`, `skip`, `position`, `length`) ; `Console`.

## Limites

- `readv`/`writev` : pas encore pris en charge (échec explicite). `mmap` et `FileChannel.map`
  donnent une copie privée du fichier (`MAP_SHARED` non émulé : les écritures ne reviennent pas au
  fichier) ; les `ByteBuffer` directs reposent sur la mémoire native émulée.
- Pas de verrous de fichiers, pas de droits Unix réels, système de fichiers de l'hôte insensible à
  la casse (`A` et `a` désignent le même fichier dans le bac à sable).
- L'entrée standard est lue de façon bloquante sans relâcher le verrou global.
- Chaque application a son propre bac à sable ; le partage entre applications (UID partagé, G5)
  n'est pas traité.

## Tests

`tests/unit/test_image.cpp` : normalisation et encodage des noms, bac à sable (écriture, ajout,
lecture et écriture positionnelles, troncature, répertoires, renommage entre montages refusé,
`..` contenu), suppression et renommage de fichiers ouverts (sémantique POSIX et repli), `/dev`, image système en lecture seule, liens internes et vers un montage
inscriptible, boucle de liens, module APEX ouvert à la demande, points de montage listés ;
modules décompressés gardés, abîmés, écrits par plusieurs fils, d'une autre image, images oubliées
(`apex_cache_*`) ; e2e `process-apex-cache-cold` et `-warm`.
Bout en bout : `libcore-demo` écrit, relit, liste et supprime un fichier, et lit les données ICU du
module i18n, avec la libcore extraite comme racine et avec l'image système (`libcore-demo-image`).
