# Feuille de route — version 3 (sans UWB)

Document de travail, ouvert le 2026-12-21. Pour reprendre le projet sans
contexte, lire d'abord [passation-ia.md](passation-ia.md).

État au soir du 2026-12-21 : la
version 3 tourne sur un boîtier maître (firmware 302), migré par le portail en
suivant la carte de migration ; les mesures du capteur s'affichent en direct
(lot 3). Le slave de cette paire n'a pas été relu depuis. Rien n'est publié.

## 1. Objectif

Disposer vite d'un système simple pour **collecter des mesures et fiabiliser les
algorithmes de chute** :

- on se connecte en Bluetooth à **chacun des deux boîtiers**, depuis Chrome
  (Android, PC ou Mac) ;
- on met à jour leur firmware, on voit les axes du capteur en direct, on les
  enregistre ;
- le boîtier maître évalue seul la logique de chute et **bipe à chaque chute
  reconnue** ;
- l'UWB n'est plus utilisé pour l'instant.

## 2. Vocabulaire

| Terme | Sens |
|---|---|
| **Maître** | Le boîtier qui a le circuit de déclenchement. Aujourd'hui il porte le firmware « responder » et apparaît sous `TIR_DFU` en mise à jour. |
| **Slave** | L'autre boîtier. Aujourd'hui il porte le firmware « initiator », apparaît sous `UWB` dans le portail et sous `UWBR_DFU` en mise à jour. |
| **Gamme UWB** | Les firmwares actuels : slave jusqu'à v14, maître jusqu'à v3. |
| **Version 3** | La nouvelle version sans UWB, objet de ce document. Firmwares numérotés à partir de 300. |

Contrôle physique à faire une fois avant de migrer, charge débranchée : lancer
« Tir test (compte à rebours 10 s) » depuis le portail. Le boîtier qui bipe
pendant 10 s est le maître.

## 3. Ce que fait la version 3

| Fonction | Maître | Slave |
|---|---|---|
| Connexion Bluetooth depuis Chrome | oui | oui |
| Mise à jour du firmware par le portail | oui | oui |
| Identité visible (rôle, version, gamme) | oui | oui |
| Axes du capteur en direct (accéléromètre et gyroscope) | oui | oui |
| Enregistrement d'une séance, horodaté | oui | oui |
| Logique de chute interne | oui | non |
| Bip à chaque chute reconnue | oui | non |
| UWB | non | non |
| Mise à feu de la charge | non (décision D1) | sans objet |

Pendant une séance, la connexion Bluetooth reste ouverte et c'est la page
Chrome qui enregistre. Sans téléphone connecté, le maître continue d'évaluer la
logique et de biper.

## 4. Comment distinguer la version 3

- **Numéros de firmware de 300 à 399.** La gamme UWB s'arrête à 14.
- **Nom Bluetooth** qui donne le rôle : `MAITRE xxxx` ou `SLAVE xxxx`, où
  `xxxx` identifie le boîtier (pour distinguer plusieurs paires).
- **Portail** : il affiche la gamme et le rôle dès la connexion, et ne montre
  que les réglages qui existent sur le boîtier connecté. Il doit continuer de
  parler aux boîtiers de la gamme UWB, sinon on ne peut pas les migrer.
- **Fichiers** : `version3_v300.zip`, jamais le mot « initiator » ou
  « responder ».
- **Code** : nouvelle branche, séparée de `feature/ota-basic-uwb`.

### 4.1 Ce que le portail attend du firmware version 3

La carte de migration est déjà écrite sur ces hypothèses. Le firmware du lot 1
doit les respecter, sinon il faut reprendre le portail.

| Point | Attendu |
|---|---|
| Service Bluetooth | Le même qu'aujourd'hui (NUS), annoncé en permanence. |
| Nom Bluetooth | `MAITRE xxxx` ou `SLAVE xxxx`. |
| `CFG,GET_ROLE` | Répond `ROLE,MAITRE` ou `ROLE,SLAVE`. |
| `CFG,GET_FW` | Répond `FW,<numéro>,<date>` avec un numéro de 300 ou plus. |
| `BOOT,DFU` | Inchangé : passe en mode mise à jour. |
| Commande inconnue | Réponse d'erreur, sans déconnexion ni redémarrage. |
| Service Changed | Activé, pour que Chrome relise les services après une mise à jour. |

Le socle ajoute : `CFG,GET_NAME` → `NAME,<nom>`, `PING` → `PONG`,
`DIAG,STATUS` → `DIAG,UWB=<état>,IMU=<OK|FAIL>,RESET=<cause du dernier
redémarrage>`. Commande inconnue : `ERR,UNKNOWN_CMD`. Rôle non reconnu :
`ROLE,INCONNU`, nom `V3 xxxx`, trois bips graves.

Mesures en direct, à partir du firmware 302 :

- `IMU,START,<25|50|100|200>` → `IMU,ON,<cadence>,<période>`, la période étant
  en battements de l'horloge du boîtier (1/32768 s). Puis une ligne par mesure :
  `#` suivi de 18 caractères base64, soit 13 octets : numéro de la période
  (8 bits), ax ay az en mg, gx gy gz bruts (±500 °/s pleine échelle), en
  entiers 16 bits signés, octet faible en premier. Une mesure tient dans une
  notification Bluetooth de 20 octets.
- `IMU,STOP` → `IMU,OFF,<périodes>,<lues>,<envoyées>,<abandonnées>,<lectures
  ratées>`. L'envoi s'arrête aussi à la déconnexion.
- Erreurs : `ERR,IMU_RATE`, `ERR,IMU_UNAVAILABLE`.
- Le numéro avance d'une unité par période écoulée : un saut signale des
  mesures perdues, et l'heure d'une mesure est numéro × période.

### 4.2 Sortie de tir du maître (constat du 2026-12-21)

Dans tous les firmwares maître de la gamme UWB depuis juin, la broche P1.9
(sortie de tir) sert aussi de broche « réveil » de la puce UWB pour le pilote
Qorvo. **À chaque démarrage, le pilote la met à l'état haut pendant environ
200 microsecondes** (`dwt_probe` → `wakeup_device_with_io`). Vérifié dans le
code et dans le firmware maître compilé. L'effet sur le circuit de tir n'a
jamais été mesuré.

Le firmware version 3 ne passe pas par ce chemin : il fournit sa propre
interface au pilote, la fonction en cause n'est pas présente dans le fichier
produit (vérifié), et P1.9 est mise à l'état bas dès la première instruction.
La gamme UWB n'est pas corrigée.

## 5. Migration depuis la gamme UWB

### 5.1 Ce qui est acquis

Vérifié dans le code et dans la configuration des bootloaders présents sur le
Mac de développement :

- nos deux boîtiers ont déjà le bootloader de mise à jour Bluetooth : aucune
  sonde n'est nécessaire pour changer de gamme. **Ce n'est pas vérifié pour les
  boîtiers des autres utilisateurs** (voir 5.6) ;
- le maître n'a pas de Bluetooth en fonctionnement. Il ne passe en mise à jour
  que sur un ordre relayé par UWB depuis le slave (bouton « Boîtier de tir →
  DFU », firmware slave v11 ou plus), ou par son port série ;
- les bootloaders refusent un firmware non signé et un numéro de version
  inférieur à celui installé. Ils **acceptent le même numéro** (réglage
  `NRF_DFU_APP_ACCEPT_SAME_VERSION` à 1, relevé dans les deux configurations) :
  on peut renvoyer un fichier après un transfert raté. `docs/ota-specification.md`
  dit à tort que le même numéro est refusé.

### 5.2 Ordre impératif : le maître d'abord

1. Lire la version du slave dans le portail. Si elle est inférieure à 11, le
   mettre d'abord à jour dans la gamme UWB (v14).
2. Les deux boîtiers allumés et proches : « Boîtier de tir → DFU », puis
   envoyer le firmware version 3 au boîtier `TIR_DFU`.
3. Vérifier que le maître apparaît dans Chrome sous son nouveau nom.
4. Seulement ensuite, mettre à jour le slave avec le firmware version 3.

**Si le slave est migré en premier, plus rien ne peut envoyer le maître en mise
à jour sans fil.** Il faut alors la sonde J-Link. Le portail demande une
confirmation avant d'envoyer un firmware version 3 à un slave dont le maître
n'a pas été vu en version 3.

### 5.3 Retour arrière

Les bootloaders restent en place : on peut revenir à un firmware avec UWB par
le portail. Mais le numéro de version ne peut pas redescendre. Un futur
firmware avec UWB devra donc porter un numéro supérieur à celui de la version 3
installée : 300 à 399 pour la version 3, 400 et plus pour la suite.

### 5.4 Risque principal

Un firmware version 3 qui démarre mais dont le Bluetooth ou la commande de mise
à jour est cassé laisse le boîtier inaccessible sans sonde : le bootloader le
considère comme valide et le lance. Parades :

- valider la première version sur un boîtier avec la sonde J-Link à portée,
  y compris une mise à jour de v300 vers v301, avant de migrer les autres ;
- retour automatique en mode mise à jour (écrit dans le socle, jamais essayé) :
  un chien de garde de 10 s redémarre le boîtier s'il se bloque ou s'il reste
  5 s sans annonce ni connexion Bluetooth ; au redémarrage suivant le firmware
  rend la main au bootloader, qui reste joignable 2 minutes sous `TIR_DFU` ou
  `UWBR_DFU`, puis relance le firmware. Le bootloader entretient lui-même ce
  chien de garde pendant une mise à jour (vérifié dans le code Nordic et dans
  les deux bootloaders compilés sur le Mac). Ce filet ne couvre pas un
  firmware dont le Bluetooth annonce mais ne répond pas aux commandes ;
- ne diffuser un fichier aux autres utilisateurs qu'après ces validations.

Conséquence du chien de garde : il continue de tourner après une mise à jour.
Si on réinstalle un jour un firmware qui ne le connaît pas (gamme UWB), le
boîtier redémarre une fois, 10 s après l'installation, puis fonctionne
normalement.

### 5.5 Carte « Migration vers la version 3 » du portail

Écrite dans `webapp/index.html`, en haut de la page. **Non publiée** : sans
firmware version 3, la procédure ne peut pas aboutir.

- Deux cases à cocher avant de commencer : charge débranchée du maître, boîtiers
  allumés et proches.
- Sept étapes, dont l'état se met à jour seul : charger le fichier, connecter le
  slave, envoyer l'ordre au maître, mettre à jour le maître, vérifier le maître,
  mettre à jour le slave, vérifier le slave.
- Protections :
  - l'étape « maître » n'envoie le fichier qu'à un appareil nommé `TIR_DFU` ;
  - l'étape « slave » reste fermée tant que le maître n'a pas été vu en
    version 3 (ou que l'utilisateur ne l'a pas attesté, après un rechargement
    de page) ;
  - la carte « Mise à jour firmware » du bas demande une confirmation avant
    d'envoyer un fichier version 3 à un slave dont le maître n'est pas fait ;
  - un slave en firmware inférieur à 11 est signalé : il ne sait pas
    transmettre l'ordre au maître et doit d'abord passer en v14.
- Le numéro de version est lu dans le fichier lui-même (300 ou plus = version 3).

Testé sans boîtier : faux Bluetooth dans Node, lecture du numéro sur les 17
paquets réels de `build/dfu_packages`, rendu contrôlé dans Chrome en largeur
ordinateur et téléphone. **Jamais essayé sur un boîtier.**

### 5.6 Boîtiers des autres utilisateurs : ce qui peut bloquer

- **Maître sans bootloader de mise à jour Bluetooth.** Il n'apparaît jamais
  sous `TIR_DFU` : migration impossible sans sonde. La carte le dit à
  l'étape 4 et demande de ne pas toucher au slave.
- **Maître avec un bootloader nommé `UWBR_DFU`.** L'étape 4 le refuse. Et avec
  la décision D2, le firmware version 3 le prendrait pour un slave. Il faudra
  un moyen de forcer le rôle (commande réservée, à définir au lot 1).
- **Slave en firmware inférieur à 11.** Il faut lui fournir aussi le paquet v14
  de la gamme UWB.
- **Clé de signature.** Les boîtiers n'acceptent que les fichiers signés avec
  notre clé ; vrai seulement si leurs bootloaders ont été produits avec elle.

À faire avant de diffuser : recenser, pour chaque paire à migrer, la version du
slave et la présence de `TIR_DFU`.

### 5.7 Premier essai sur boîtier (à faire)

Sonde J-Link à portée, charge débranchée du maître.

1. Ouvrir la page locale : `cd webapp && python3 -m http.server 8000`, puis
   `http://localhost:8000` dans Chrome sur le Mac.
2. Suivre la carte de migration avec `build/dfu_packages/version3_v300.zip`,
   maître d'abord.
3. Attendu sur le maître : deux bips au démarrage, visible sous
   `MAITRE xxxx`, le portail affiche « version 3 — firmware 300 ».
4. Attendu sur le slave : un bip, visible sous `SLAVE xxxx`.
5. Dans la console du portail, `DIAG,STATUS` doit répondre
   `DIAG,UWB=SLEEP_SENT,IMU=OK,...`.
6. Mettre à jour chaque boîtier de v300 vers v301
   (`version3_v301.zip`, même firmware) depuis la carte « Mise à jour
   firmware ».
7. Couper une mise à jour en cours, vérifier que le boîtier reste sous
   `TIR_DFU` / `UWBR_DFU` et accepte un nouvel envoi.
8. Mesurer la consommation, pour savoir si la puce UWB dort vraiment.

Si un boîtier ne réapparaît pas après l'étape 2 : attendre 20 s et chercher
`TIR_DFU` / `UWBR_DFU` dans Chrome (retour automatique) avant de sortir la
sonde.

## 6. Étapes

| Lot | Contenu | Validé quand |
|---|---|---|
| **0. Départ propre** | **Fait le 2026-12-21.** État de la gamme UWB enregistré dans git, étiquette `gamme-uwb-2026-12-21`, branche `version-3` créée. Non envoyé sur GitHub. | Les deux firmwares se compilent depuis cet état (vérifié, voir 9). |
| **1. Socle** | **Fait, validé sur un boîtier maître le 2026-12-21** (`src/v3/main_v3.c`, configuration `version3_debug`). Bluetooth, mise à jour, identité selon 4.1, bips de démarrage (maître 2, slave 1), puce UWB mise en sommeil, capteur initialisé, retour automatique en mise à jour. Reste : forcer le rôle à la main (5.6). | Vu sur le boîtier `MAITRE 6358` : migration depuis la gamme UWB par le portail, rôle reconnu, commandes, mises à jour 300 → 301 → 302. **Non vérifiés** : retour automatique par le chien de garde, sommeil réel de la puce UWB (consommation), mise à jour interrompue. |
| **2. Portail et migration** | Carte de migration écrite (5.5). Reste : le portail propose lui-même le fichier (D6), adapter le reste de la page au boîtier connecté (masquer les réglages UWB en version 3), publier (D8). | Une paire réelle migrée dans l'ordre, sans sonde, en suivant la carte. |
| **3. Mesures en direct** | **Firmware 302 et carte « Mesures en direct » du portail, écrits le 2026-12-21.** Six axes sur 10 secondes, 25 à 200 mesures par seconde, taux de pertes affiché. Reste : 400 mesures par seconde (demande des paquets Bluetooth plus gros), aide au repérage du sens du capteur. | Mesuré depuis le Mac (outil Python, pas Chrome) sur `MAITRE 6358` : 50, 100 et 200 mesures par seconde pendant 10 s chacune, aucune perte. **À faire** : même mesure dans Chrome sur Mac et sur Android, et sur le slave. |
| **4. Enregistrement** | Séance enregistrée par la page, export CSV avec l'horloge du boîtier, un numéro d'ordre par mesure, la date et l'heure. | Séance de 30 min relue sans trou non signalé. |
| **5. Logique de chute** | Sur le maître : les trois règles (OTB, low side appui réduit, low side appui très faible), montage du capteur réglé depuis le portail, bip à chaque chute, événement horodaté envoyé à la page. | Mêmes instants de déclenchement que la simulation sur des signaux rejoués ; essais manuels notés. |
| **6. Conditions réglables** | Seuils et durées modifiables depuis le portail, gardés en mémoire. | Un seuil changé depuis le portail change le comportement sans nouveau firmware. |
| **3b. Liaison vélo → veste (ESB)** | **Firmware 303, écrit le 2026-12-21** ([liaison-velo-veste-esb.md](liaison-velo-veste-esb.md)). Radio directe entre les boîtiers en plus du Bluetooth : mesures du vélo 100 fois par seconde, événements (essai, choc, freinage), recalage des horloges, bip sur la veste. Carte « Liaison vélo → veste » du portail. Reste : appairage propre à chaque paire, sens du capteur vélo pour le freinage, capteur de roue. | Fait le 2026-12-21 sur la paire en 308 : 10 événements sur 10, 2 à 11 ms, 14 % de paquets perdus avec le Bluetooth connecté. **À faire** : essai depuis la page dans Chrome, mesure sans Bluetooth et boîtiers portés. |
| **7. Hors connexion** (option) | Le maître garde en mémoire les chutes reconnues, avec quelques secondes de mesures, pour relecture ultérieure. | Chute reconnue téléphone éteint, relue ensuite avec sa date. |

Hors périmètre pour l'instant : mise à feu réelle, retour de l'UWB, application
iPhone.

## 7. Décisions

Prises (confirmées le 2026-12-21) :

- **D1. Mise à feu.** En version 3, la sortie de tir n'est jamais activée. Le
  maître bipe seulement, puis se réarme seul après un court délai.
- **D2. Un seul fichier pour les deux boîtiers.** Le firmware lit le nom du
  bootloader déjà présent (`TIR_DFU` ou `UWBR_DFU`) pour savoir s'il est maître
  ou slave. On ne peut plus envoyer le mauvais fichier au mauvais boîtier.
  Faisabilité vérifiée sur les binaires des bootloaders, pas encore sur un
  boîtier.
- **D5. Nom.** « Version 3 » ; nom Bluetooth `MAITRE xxxx` / `SLAVE xxxx`.
- **D6. Diffusion du fichier.** Le portail propose lui-même le fichier
  version 3, et le paquet v14 de la gamme UWB pour les slaves trop anciens. Le
  choix manuel d'un fichier reste possible. Conséquence : le portail étant
  public, ces fichiers deviennent téléchargeables par n'importe qui. Les
  boîtiers n'acceptent que nos fichiers signés, et la clé de signature ne
  quitte pas le Mac de développement. Pas encore codé.
- **D8. Publication.** La carte de migration n'est mise en ligne qu'avec le
  firmware version 3 validé.

Encore ouvertes :

- **D3. Cadence du capteur.** 400 mesures par seconde sur les deux boîtiers
  (nécessaire aux règles), ou moins sur le slave.
- **D4. Délai de réarmement après un bip.** Valeur à choisir (quelques
  secondes).
- **D7. Numérotation.** 300 à 399 retenu pour coller au nom « version 3 » ;
  choix fait en écrivant la carte de migration, à valider.

## 8. Points à mesurer, non acquis

- **Capteur du maître `MAITRE 6358`.** Immobile, il affiche 1,07 g au lieu de
  1 g (−0,26 / −0,03 / 1,04 g). À comparer avec le slave avant de fixer des
  seuils en g.
- **Installer un fichier complet à la sonde sur une carte non vierge.** Effacer
  d'abord toute la zone du firmware : l'outil n'efface que les pages qu'il
  écrit, et un reste d'ancien firmware fait refuser le nouveau au bootloader
  (vu le 2026-12-21).

- **Débit Bluetooth vers Chrome.** Les réglages actuels sont au minimum
  (paquets de 20 octets). Il faut les agrandir et mesurer ce qui passe
  réellement à 400 mesures par seconde.
- **Enregistrement long sur téléphone.** Chrome peut suspendre une page quand
  l'écran s'éteint. À tester ; au besoin la page demandera de garder l'écran
  allumé.
- **Autonomie.** Elle devrait augmenter sans UWB, à condition que la puce UWB
  soit bien en sommeil. À mesurer.
- **Sens du capteur dans chaque boîtier.** Inconnu aujourd'hui ; le lot 3 sert
  aussi à le relever.

## 9. État du code au départ

- Tout le travail fait depuis le 31 août est enregistré dans git sur la
  branche `feature/ota-basic-uwb`, étiquette `gamme-uwb-2026-12-21`. La
  version 3 se développe sur la branche `version-3`.
- Cet état se compile (slave et maître, aucun avertissement, vérifié le
  2026-12-21 dans un dossier séparé). Le slave v14 a démarré sur un boîtier ;
  le maître v3 n'a jamais tourné.
- La réécriture de la logique de chute (`src/common/fall_detect.c`, les trois
  nouvelles règles) passe son test sur le Mac (`tools/host_tests/run.sh`,
  mouvements simulés). **Jamais essayée sur un boîtier ni sur des mesures
  réelles.** Son calcul ne dépend pas de l'UWB : il sera repris au lot 5.
- Les paquets v14 (slave) et v3 (maître) contiennent encore l'ancienne logique
  de chute. **Ils ne sont pas dans git** (dossier `build/` exclu) et on ne peut
  plus les reconstruire à l'identique : le code enregistré contient des
  modifications faites après eux. Les fichiers `build/dfu_packages/*.zip` du
  Mac de développement sont les seuls exemplaires.
- Non enregistrés, laissés en place : `samples/` (188 Mo de mesures) et
  `log.log`.
- La version de la simulation qui contient les nouveaux seuils n'est pas sur le
  Mac de développement : la logique a été écrite d'après leur description.
