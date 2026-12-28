# Certificats d'un service de récupération des clés, pour les essais

Les deux fichiers qu'un agent de récupération donne à `RecoveryController.initRecoveryService` :
la liste des certificats de son service (`cert.xml`, série 7) et sa signature (`sig.xml`), avec une
version plus ancienne (`cert-old.xml`, série 6) et la racine qui les garantit (`root.der`).

Ils sont faits par `generate.sh`, avec des clés d'essai qui ne sont pas gardées ; ils expirent dans
cent ans. Les données d'essai d'AOSP ne servent pas : leur signature ne correspond pas à leur
fichier (vérifié avec openssl), et AOSP a désactivé les tests qui les emploient (b/281583079).

Les octets des fichiers sont signés : ne pas les modifier, fins de ligne comprises.

Utilisés par le test `e2e-process-recovery` (`aa.host.RecoveryProbe`).
