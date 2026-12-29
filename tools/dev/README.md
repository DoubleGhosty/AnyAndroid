# Outils de développement

Aides pour travailler sur le vrai framework d'Android (G2/G3). Elles lisent des fichiers
extraits de l'image système, qui ne vont jamais dans le dépôt (`tools/fetch-android-inputs.sh`
les place hors du dépôt, dans le dossier noté ici `$AA_INPUTS`).

| Outil | Usage |
|---|---|
| `jarapi.py` | API réelle d'un jar ou d'un DEX : classes, méthodes (drapeaux, descripteurs), natives, champs avec leurs constantes, vidage complet. Sert à vérifier une signature native ou une déclaration de `runtime/android-host/stubs/` avant de l'écrire. |
| `dis.sh` | Désassemble une classe (`anyandroid inspect --disasm`), avec un cache par classe ; filtre par nom de méthode. |
| `launch.sh` | Recompile puis lance le lanceur J4 (`aa.host.Launcher`) avec `--trace-services` ; affiche la fin de la sortie et la chaîne d'exceptions. |
| `try-location.sh` | Essai **manuel** de la vraie position du PC, par son propriétaire (`AA_INPUTS=C:/aosp tools/dev/try-location.sh`) : ouvre `location-demo` dans une fenêtre, qui montre la position sans l'écrire nulle part. Aucun test ne le lance. |
| `sample.cpp`, `sample_report.py` | Profileur par échantillonnage pour Windows : `sample.exe` lance une commande et relève toutes les ~1 ms la pile de chaque thread du processus et de ses descendants ; `sample_report.py` les symbolise (`addr2line`) et donne le temps propre et inclusif par fonction, attentes exclues. |
| `Bench.java` | Banc de l'interpréteur (boucles, appels d'interface et virtuels, tableau, collections), chronométré de l'intérieur. |

Extraire les jars une fois :

```
wine build/apps/cli/anyandroid.exe image cat Z:$AA_INPUTS/aosp17/system.img \
    /system/framework/framework.jar --output Z:$AA_INPUTS/dex/framework.jar
```

Exemples :

```
python3 -I tools/dev/jarapi.py $AA_INPUTS/dex/framework.jar natives 'android.graphics.Matrix$ExtraNatives'
python3 -I tools/dev/jarapi.py $AA_INPUTS/dex/framework.jar fields 'android.view.Display$Mode'
tools/dev/dis.sh $AA_INPUTS/dex/framework.jar android.graphics.Typeface preloadFontFile
AA_INPUTS=/chemin/entrees tools/dev/launch.sh
```

Profiler un démarrage (MSYS2 UCRT64, binaire RelWithDebInfo) :

```
g++ -O2 -municode -o sample.exe tools/dev/sample.cpp -lpsapi -lwinmm -ldbghelp
sample.exe samples.txt build/apps/cli/anyandroid.exe exec --bootclasspath $AA_INPUTS/libcore17 \
    --system-image $AA_INPUTS/aosp17/system.img --host-dex build/apps/cli/anyandroid-host.dex \
    DeskClock.apk aa.host.ProcessLauncher com.android.deskclock --until-resumed
python3 -I tools/dev/sample_report.py samples.txt build/apps/cli/anyandroid.exe
```

Redessiner les photos des tests de Gallery2 (Windows) :

```
powershell -ExecutionPolicy Bypass -File tools/dev/test-photos.ps1 tests/e2e/data/media
```

Banc de l'interpréteur (javac, puis D8 du jar de R8) :

```
javac --release 8 -d bench tools/dev/Bench.java
java -cp $AA_INPUTS/tools/r8-9.5.23.jar com.android.tools.r8.D8 --release --min-api 26 \
    --output bench.jar bench/*.class
build/apps/cli/anyandroid.exe exec --bootclasspath $AA_INPUTS/libcore17 \
    --system-image $AA_INPUTS/aosp17/system.img bench.jar Bench
```

Les entrées d'une image Android sont des données non fiables : lancer Python avec `-I`.
