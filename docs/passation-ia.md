# Passation — où en est le projet (2026-12-21)

Document pour une IA (ou une personne) qui reprend le projet sans avoir suivi
la suite. Il se suffit à lui-même. Le détail du plan est dans
[feuille-de-route-sans-uwb.md](feuille-de-route-sans-uwb.md).

## 1. L'essentiel

- **Produit** : déclencheur d'airbag pour cavalier. Deux boîtiers par paire,
  chacun avec un module DWM3001C (nRF52833 + puce UWB DW3110) et un capteur de
  mouvement BMI323.
- **Avant** (« gamme UWB ») : les deux boîtiers mesuraient leur distance en UWB,
  un seul parlait en Bluetooth, des règles de distance et d'inclinaison
  déclenchaient le tir.
- **Maintenant** (« version 3 ») : décision du 2026-12-21 de faire une version
  **sans UWB**, pour collecter des mesures et fiabiliser les algorithmes de
  chute. Chaque boîtier se connecte directement en Bluetooth depuis Chrome.
- **Où on en est** : la version 3 tourne sur un boîtier maître réel, migré sans
  sonde par le portail. Il envoie les mesures de son capteur en direct. Le
  firmware 303 ajoute une liaison radio directe vélo → veste en ESB
  ([liaison-velo-veste-esb.md](liaison-velo-veste-esb.md)), qui fonctionne
  depuis le 307 : essayée sur la paire en 308, 10 événements sur 10 reçus,
  en 2 à 11 ms. Le 309 trace dans la page les paquets envoyés (vélo) et reçus
  (veste), avec les événements. La logique de chute n'est pas encore
  dans la version 3. Branche `version-3` et étiquette envoyées sur GitHub le
  2026-12-21 ; portail non publié.
- **Prochaine action** : voir la section 9.

## 2. Travailler avec Romain

- Répondre en **français**, court, en mots simples, sans émojis. Il lit vite,
  souvent en réunion ou les mains sur les boîtiers.
- Citer les fichiers par des liens relatifs au dépôt.
- **Dire ce qui est vérifié et ce qui ne l'est pas.** Il a été trompé une fois
  par une affirmation vérifiée sur une seule version du code (voir 8, « ordre
  relayé »).
- **Pas de soudure sur les cartes.** Tout passe par le Bluetooth ou par le
  connecteur de programmation.
- Depuis le 2026-12-21, Romain laisse faire sans demander : envoyer sur
  GitHub, publier le portail, mettre à jour les boîtiers. Demander encore
  avant ce qui est risqué et sans retour : effacer, écrire à la sonde dans un
  boîtier qu'il n'a pas désigné, tout ce qui touche la sortie de tir.
- Il n'a pas toujours la sonde J-Link. Le 2026-12-21 il a utilisé un
  Raspberry Pi Pico 2 W comme sonde (voir 7.4).

## 3. Vocabulaire et pièges de noms

| Terme | Sens |
|---|---|
| **Maître** | Le boîtier qui porte le circuit de tir. Aussi appelé « boîtier de tir » ou « veste ». Dans le code de la gamme UWB : `responder`. En mise à jour : `TIR_DFU`. |
| **Slave** | L'autre boîtier (« boîtier selle », « émetteur »). Dans le code : `initiator`. En fonctionnement UWB il s'appelle `UWB` en Bluetooth ; en mise à jour : `UWBR_DFU`. |
| **Gamme UWB** | Les anciens firmwares : slave v1 à v14, maître v1 à v3. Figée. |
| **Version 3** | Le nouveau firmware sans UWB, numéros 300 à 399. Un seul fichier pour les deux boîtiers. |
| **DFU / OTA** | Mise à jour du firmware par Bluetooth, par le bootloader Nordic. |
| **Portail** | La page web [webapp/index.html](../webapp/index.html), qui parle aux boîtiers par Web Bluetooth. |

Pièges :

- Des documents et commentaires anciens appellent l'`initiator` « la veste ».
  **C'est faux** : la veste est le maître, donc le `responder`.
- [ota-specification.md](ota-specification.md) dit qu'un firmware de même
  numéro est refusé. **Faux** : le même numéro est accepté, seul un numéro plus
  bas est refusé.
- [ai-handoff.md](ai-handoff.md) date de juin et décrit un état dépassé.

## 4. Matériel

- Module DWM3001C : nRF52833, 512 Ko de flash, 128 Ko de RAM, SoftDevice S113
  7.2.0.
- Capteur BMI323 en SPI (SPIM2) : SCK P0.17, MOSI P0.20, MISO P0.21, CS P0.11.
  Réglé sur ±8 g et ±500 °/s.
- Puce UWB en SPI (SPIM3) : SCK P0.03, MOSI P0.08, MISO P0.29, CS P1.06,
  IRQ P1.02, RESET P0.25.
- Buzzer P1.5 (les deux boîtiers). **Sortie de tir P1.9** (maître). LEDs P0.4,
  P0.5, P0.22, P0.14.
- Connecteur de programmation J1, 5 broches : 1 = +3 V, 2 = RESET,
  3 = SWD CLK, 4 = SWD DIO, 5 = masse.
- L'adaptateur série (UART) a été arraché en août : plus de liaison série.

Mémoire flash :

| Adresse | Contenu |
|---|---|
| 0x00000 | MBR + SoftDevice S113 |
| 0x1C000 | Firmware (jusqu'à 0x59000 pour la version 3 et le slave UWB) |
| 0x59000 – 0x77000 | Boîte noire du slave UWB (non utilisée en version 3) |
| 0x77000 | Réglages du slave UWB (non utilisés en version 3) |
| 0x78000 | Bootloader de mise à jour Bluetooth |
| 0x7F000 | Réglages du bootloader ; le mot n° 2 est le numéro de version du firmware |

## 5. État réel des boîtiers

Relevé par Bluetooth depuis le Mac le 2026-12-21.

| Boîtier | État | Source |
|---|---|---|
| Maître de la paire en cours (carte `12fb3789`, nom Bluetooth `MAITRE 6358`) | Version 3, **firmware 314** (4 LED allumées, puce UWB en réception permanente pour charger la batterie externe), bootloader `TIR_DFU` | Lu directement (17 h 40) |
| Slave de la même paire (nom Bluetooth `SLAVE B244`) | Version 3, **firmware 312**, bootloader `UWBR_DFU`, rôle SLAVE reconnu | Lu directement (17 h 40) |
| Paire du 15 octobre | Maître avec bootloader `TIR_DFU`, firmware UWB v1 ou v2 ; slave en v11 ou plus | Historique, non relu |
| Boîtiers d'autres utilisateurs | Nombre et état inconnus. Ils devront être migrés. | — |

Sauvegarde de la carte `12fb3789` avant toute écriture :
`build/backups/carte_12fb3789_avant_flash_20261221_flash.bin`.

Première chose à faire en reprenant : relire l'état du slave (section 7.3).

## 6. État du code

### 6.1 Git

- Branche de travail : **`version-3`**.
- Étiquette `gamme-uwb-2026-12-21` : dernier état de la gamme UWB.
- Branche `version-3` et étiquette `gamme-uwb-2026-12-21` envoyées sur
  `origin` (GitHub `rnicaise/UdevWfreeB`) le 2026-12-21.
- Hors git, sur ce Mac seulement :
  - `build/` : tous les paquets firmware, les bootloaders compilés, les
    sauvegardes ;
  - `secrets/dfu_private.pem` : **la clé qui signe les mises à jour**. Sans
    elle, plus aucune mise à jour sans fil des boîtiers existants ;
  - `nRF5_SDK_17.1.0_ddde560/` : SDK Nordic ;
  - `samples/` (188 Mo de mesures) et `log.log`.

### 6.2 Fichiers qui comptent

| Fichier | Rôle |
|---|---|
| [src/v3/main_v3.c](../src/v3/main_v3.c) | Tout le firmware version 3 |
| [src/ble/ble_nus_bridge.c](../src/ble/ble_nus_bridge.c) | Bluetooth : service série (NUS), annonce, envoi et réception de lignes |
| [src/accel/accel.c](../src/accel/accel.c) | Capteur BMI323 |
| [src/board/pyro_buzzer.c](../src/board/pyro_buzzer.c) | Bips |
| [src/common/fall_detect.c](../src/common/fall_detect.c) | Logique de chute réécrite (pas encore branchée dans la version 3) |
| [webapp/index.html](../webapp/index.html) | Portail : une seule page, sans dépendance |
| [tools/dfu/make_dfu_package.sh](../tools/dfu/make_dfu_package.sh) | Fabrique un paquet de mise à jour signé |
| [tools/dfu/ble_dfu_upload.py](../tools/dfu/ble_dfu_upload.py) | Met à jour un boîtier par Bluetooth depuis le Mac |
| [tools/host_tests/run.sh](../tools/host_tests/run.sh) | Tous les tests sans boîtier |
| [src/initiator/main_initiator.c](../src/initiator/main_initiator.c), [src/responder/main_responder.c](../src/responder/main_responder.c) | Gamme UWB (figée) |

### 6.3 Ce que fait le firmware version 3 (302, et 303 pour la liaison ESB)

- **Sécurité** : la sortie de tir P1.9 est mise à l'état bas à la première
  instruction et n'est jamais activée.
- **Rôle** : il cherche `TIR_DFU` ou `UWBR_DFU` dans la mémoire du bootloader.
  Maître → nom `MAITRE xxxx`, deux bips. Slave → `SLAVE xxxx`, un bip. Aucun des
  deux → `V3 xxxx`, trois bips graves, `ROLE,INCONNU`.
- **Puce UWB** : mise en sommeil profond au démarrage.
- **Chien de garde** de 10 s. S'il se déclenche (blocage, ou 5 s sans annonce
  ni connexion Bluetooth), le démarrage suivant rend la main au bootloader en
  mode mise à jour pendant 2 minutes.
- **Commandes** (texte, une par ligne, par le service série Bluetooth) :

| Commande | Réponse |
|---|---|
| `CFG,GET_ROLE` | `ROLE,MAITRE`, `ROLE,SLAVE` ou `ROLE,INCONNU` |
| `CFG,GET_FW` | `FW,<numéro>,<date de compilation>` |
| `CFG,GET_NAME` | `NAME,<nom>` |
| `DIAG,STATUS` | `DIAG,UWB=<état>,IMU=<OK ou FAIL>,RESET=<cause du dernier démarrage>` |
| `PING` | `PONG` |
| `BOOT,DFU` | `ACK,BOOT_DFU`, puis passage en mode mise à jour |
| `IMU,START,<25, 50, 100 ou 200>` | `IMU,ON,<cadence>,<période>,<heure de départ>` (le dernier champ depuis 303), puis une ligne par mesure |
| `TIME`, `ESB,...` (303) | Heure du boîtier, liaison vélo → veste : voir [liaison-velo-veste-esb.md](liaison-velo-veste-esb.md) |
| `IMU,STOP` | `IMU,OFF,<périodes>,<lues>,<envoyées>,<abandonnées>,<lectures ratées>` |
| autre | `ERR,UNKNOWN_CMD`, sans déconnexion ni redémarrage |

- **Format d'une mesure** : `#` puis 18 caractères base64, soit 13 octets :
  numéro de la période (8 bits), accélération x y z en mg, rotation x y z brute
  (multiplier par 500/32768 pour des °/s), en entiers 16 bits signés, octet
  faible en premier. Une mesure = un paquet Bluetooth de 20 octets. Le numéro
  avance d'un par période : un saut signale des mesures perdues.

### 6.4 Portail

- **En ligne** (https://rnicaise.github.io/uwb-ota-portal/, dépôt
  `rnicaise/uwb-ota-portal`) : ancienne page, gamme UWB seulement.
- **En local** ([webapp/index.html](../webapp/index.html)) : la même, plus deux
  cartes :
  - « Migration vers la version 3 » : deux cases à cocher, sept étapes, des
    protections contre le mauvais ordre ;
  - « Mesures en direct » : visible seulement avec un boîtier version 3 ;
    courbes d'accélération et de rotation sur 10 s, taux de pertes.
- Pour l'ouvrir : `cd webapp && python3 -m http.server 8000`, puis
  `http://localhost:8000` dans Chrome. Web Bluetooth exige `localhost` ou HTTPS.
- **Défaut connu** : connecté à un boîtier version 3, la page montre encore les
  cartes de la gamme UWB (profil, règles, tir test) et affiche trois
  `ERR,UNKNOWN_CMD` en rouge. Sans conséquence, à nettoyer.
- Décision de Romain : **ne publier que lorsque la version 3 est validée.**

## 7. Recettes

### 7.1 Compiler et fabriquer un paquet

```sh
cmake --preset version3_debug && cmake --build --preset version3_debug
DFU_SD_REQ=0x102 tools/dfu/make_dfu_package.sh build/version3_debug/version3.hex \
  secrets/dfu_private.pem build/dfu_packages/version3_v303.zip 303
```

Prochain numéro libre : **315**. Chaque paquet prend un numéro supérieur au
précédent.

### 7.2 Mettre à jour un boîtier version 3 depuis le Mac

```sh
.venv/bin/python tools/dfu/ble_dfu_upload.py build/dfu_packages/version3_v303.zip "MAITRE 6358" TIR_DFU
```

Arguments : paquet, nom Bluetooth du boîtier, nom de son bootloader (`TIR_DFU`
pour un maître, `UWBR_DFU` pour un slave). **Le premier essai échoue souvent**
(erreur 0x05 ou CRC) : relancer la même commande, le boîtier est resté en mode
mise à jour.

### 7.3 Interroger un boîtier depuis le Mac

`bleak` est installé dans `.venv`. Les écritures sont limitées à 20 octets.

```python
import asyncio
from bleak import BleakScanner, BleakClient
RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"   # écriture
TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"   # notifications
async def main():
    dev = await BleakScanner.find_device_by_name("MAITRE 6358", timeout=10)
    out = bytearray()
    async with BleakClient(dev) as c:
        await c.start_notify(TX, lambda _, d: out.extend(d))
        for cmd in ("CFG,GET_ROLE", "CFG,GET_FW", "DIAG,STATUS"):
            await c.write_gatt_char(RX, (cmd + "\n").encode(), response=False)
            await asyncio.sleep(0.6)
    print(out.decode())
asyncio.run(main())
```

Sur un boîtier de la **gamme UWB**, ne pas envoyer de commande inconnue : il
répond par une erreur et redémarre.

### 7.4 Sonde : Raspberry Pi Pico 2 W

- Le Pico contient le firmware `debugprobe_on_pico2.uf2`.
- Câblage : J1 broche 3 → GP2, broche 4 → GP3, broche 5 → GND. Ne pas relier le
  +3 V ni RESET. Boîtier allumé sur sa batterie.
- Lire sans arrêter le boîtier :
  `openocd -f interface/cmsis-dap.cfg -f target/nrf52.cfg -c "adapter speed 400" -c init -c "mdw 0x10000060 2" -c exit`
- Installer un fichier complet :
  `openocd -f interface/cmsis-dap.cfg -f target/nrf52.cfg -c "adapter speed 1000" -c "program <fichier.hex> verify reset exit"`
- **Sur une carte qui contient déjà un firmware, effacer d'abord la zone du
  firmware** (`halt`, puis `flash erase_address 0x1C000 0x5C000`). `program`
  n'efface que les pages qu'il écrit ; un reste d'ancien firmware fausse le
  contrôle du bootloader, qui reste bloqué en mode mise à jour.
- Fichiers complets prêts dans `build/dfu_packages/` :
  `responder_gena_ble_first_flash_v1.hex` (maître UWB + bootloader `TIR_DFU`,
  validé) et `version3_maitre_first_flash_v300.hex` (maître version 3, jamais
  installé).

### 7.5 Tests sans boîtier

```sh
tools/host_tests/run.sh
```

Il doit afficher cinq lignes « OK ». Il teste la page (migration, mesures en
direct, anciennes cartes), le codage des mesures par le firmware, et la logique
de chute. Le test de migration lit les vrais paquets de `build/dfu_packages`.

### 7.6 Publier le portail (seulement avec l'accord de Romain)

```sh
gh repo clone rnicaise/uwb-ota-portal /tmp/uwb-ota-portal
cp webapp/index.html /tmp/uwb-ota-portal/index.html
cd /tmp/uwb-ota-portal && git add -A && git commit -m "..." \
  && git -c credential.helper= -c 'credential.helper=!gh auth git-credential' push
```

Le compte `gh` actif doit être `rnicaise` (pas `roud33`). GitHub Pages garde
l'ancienne page 10 minutes : recharger avec Cmd+Shift+R.

## 8. Ce qui est vérifié, et ce qui ne l'est pas

| Sujet | État |
|---|---|
| Migration d'un maître de la gamme UWB vers la version 3 par le portail | **Fait sur un boîtier** (par Romain, en suivant la carte) |
| Reconnaissance du rôle par le nom du bootloader | **Vu** sur un maître. Pas vu sur un slave. |
| Mise à jour d'une version 3 vers une autre (300 → 301 → 302) | **Fait sur un boîtier** |
| Mesures en direct à 50, 100, 200 par seconde | **Mesuré : aucune perte sur 10 s**, depuis le Mac avec l'outil Python |
| Carte « Mesures en direct » dans Chrome avec un vrai boîtier | Non essayé (testée avec des mesures simulées) |
| Portail sur Android | Non essayé pour la version 3 |
| Retour automatique en mise à jour (chien de garde) | Écrit, jamais déclenché |
| Sommeil réel de la puce UWB | Ordre envoyé ; consommation non mesurée |
| Mise à jour interrompue puis reprise, en version 3 | Non essayé |
| Logique de chute réécrite (`fall_detect.c`) | **Test sur Mac réussi** (19 mouvements simulés, 24 montages, écart maximal 4,4 ms). Jamais sur un boîtier ni sur des mesures réelles. Écrite d'après la description de Romain, pas comparée à sa simulation. |
| Firmwares UWB slave v13 et v14, maître v3 | v14 démarre et relaie l'ordre de mise à jour (vu). Leurs fonctions nouvelles (cadence réduite, logique de la veste) : jamais essayées. |
| 400 mesures par seconde en Bluetooth | Impossible avec les réglages actuels (paquets de 20 octets) |

Faits de sécurité établis en lisant le code et les firmwares compilés :

- **Gamme UWB, maître** : à chaque démarrage, la sortie de tir P1.9 passe à
  l'état haut environ 200 microsecondes (le pilote UWB s'en sert comme broche
  de réveil). Effet sur le circuit de tir jamais mesuré. Non corrigé. La
  version 3 ne le fait pas.
- **Ordre relayé** : un maître dont le firmware date du 9 au 15 juin prend
  **n'importe quel** ordre relayé par le slave pour un ordre de tir (compte à
  rebours de 10 s). À partir du 16 juin, seuls les deux codes de tir tirent.
- Conséquence : **charge débranchée** pour tout essai, et jamais d'ordre relayé
  vers un maître de firmware inconnu.

## 9. Suite

Dans l'ordre proposé :

1. **Liaison vélo → veste** : essayer la carte dans Chrome, mesurer sans
   connexion Bluetooth et boîtiers portés, réduire les pertes, appairage par
   paire ([liaison-velo-veste-esb.md](liaison-velo-veste-esb.md), section 6).
2. **Essayer la carte « Mesures en direct » dans Chrome**, sur Mac puis sur
   Android, avec les deux boîtiers. Noter les pertes affichées.
3. **Relever le sens du capteur** dans chaque boîtier avec cette carte (quel
   axe voit la gravité, lequel pointe à gauche). La logique de chute en a
   besoin.
4. **Nettoyer le portail** pour la version 3 : masquer les cartes UWB, ne plus
   envoyer les requêtes UWB.
5. **Enregistrement** : sauvegarder une séance en CSV depuis la page (lot 4 de
   la feuille de route).
6. **Logique de chute sur le maître**, avec un bip à chaque chute reconnue
   (lot 5). Le calcul existe déjà ; il reste à le brancher dans le firmware
   version 3. Il tournera dans le boîtier, à 400 mesures par seconde, sans
   dépendre du débit Bluetooth.
7. **400 mesures par seconde vers la page** : agrandir les paquets Bluetooth.
   Cela déplace le début de la mémoire réservée au firmware ; à faire sonde
   branchée.
8. **Le portail propose lui-même le fichier** de mise à jour (décidé, pas
   codé), puis publication.
9. À prévoir : forcer le rôle à la main (maître dont le bootloader ne s'appelle
   pas `TIR_DFU`), recenser les boîtiers des autres utilisateurs.

Questions posées à Romain, sans réponse à ce jour :

- Corriger l'impulsion sur la sortie de tir dans la gamme UWB (firmware maître
  v4) ?
- Numéros 300 à 399 pour la version 3 : choisis sans validation explicite.
- Cadence du capteur sur le slave, délai de réarmement après un bip.
- « Chrome n'ouvre plus le Bluetooth sur nos téléphones » : iPhone ou Android ?
  (Chrome sur iPhone ne sait pas faire de Web Bluetooth.)

## 10. Pièges déjà rencontrés

- **Ordre de migration : le maître d'abord.** Dans la gamme UWB, le maître ne
  passe en mise à jour que sur un ordre relayé par le slave (v11 ou plus). Un
  slave déjà en version 3 ne peut plus le relayer.
- **Un maître sans bootloader Bluetooth** ignore cet ordre et n'apparaît jamais
  sous `TIR_DFU`. Seule une sonde le règle. Signe : après l'ordre, il continue
  de mesurer en UWB.
- **Gamme UWB : le mauvais fichier sur le mauvais boîtier est accepté** (même
  clé de signature) et ne se rattrape qu'à la sonde. La version 3 supprime ce
  risque avec un fichier unique.
- **Les numéros ne redescendent pas.** Un boîtier en version 3 refuse les
  paquets v14 ou v3. Pour revenir à l'UWB, il faudra les refaire avec un numéro
  de 400 ou plus.
- **Le chien de garde continue de tourner** après une mise à jour. Un firmware
  qui ne le connaît pas, installé après une version 3, redémarre une fois au
  bout de 10 s.
- **Dans Chrome**, un boîtier en mode mise à jour n'apparaît que par le bouton
  « Mettre à jour », jamais par « Se connecter ».
- **Gamme UWB** : toute commande fait redémarrer le slave une seconde après ;
  la mesure UWB est en pause tant qu'un téléphone est connecté.
- **macOS garde en mémoire les anciens noms Bluetooth.** Se fier au service
  annoncé, pas au nom.
- **Ne pas arrêter le processeur à la sonde quand le Bluetooth tourne** : le
  SoftDevice plante. Les lectures de mémoire sans arrêt fonctionnent.
- **Changer les réglages Bluetooth** (taille des paquets, nombre de liaisons)
  change la mémoire que le SoftDevice réclame. Si le début de la RAM du
  firmware n'est pas ajusté, le Bluetooth ne démarre pas.
- **`nrfjprog` ne marche pas** avec la sonde J-Link EDU Mini sur ce Mac ;
  utiliser `JLinkExe`, ou le Pico avec OpenOCD.

## 11. Autres documents

| Document | Fiabilité |
|---|---|
| [feuille-de-route-sans-uwb.md](feuille-de-route-sans-uwb.md) | À jour. Plan, décisions, détail de la migration. |
| [ota-specification.md](ota-specification.md) | Mise à jour sans fil de la gamme UWB. Deux erreurs connues (section 3). |
| [ai-handoff.md](ai-handoff.md), [nordic-secure-dfu.md](nordic-secure-dfu.md) | Juin, dépassés. |
| [ble-product-roadmap.md](ble-product-roadmap.md), [target.md](target.md), [quality-assumptions.md](quality-assumptions.md), [uwb-quality-audit.md](uwb-quality-audit.md) | Anciens, non relus pour cette passation. |
