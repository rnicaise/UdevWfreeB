# Cahier des charges — Mise à jour firmware OTA (Over-The-Air)

Système UWB de déclenchement — boîtiers DWM3001C (nRF52833 + DW3110)
Version du document : 1.0 — 2026-11-04
Périmètre firmware : initiator (veste) ≥ v12, responder (boîtier de tir) ≥ v1

---

## 1. Objet et périmètre

### 1.1 Objet

Ce document spécifie le fonctionnement complet de la chaîne de mise à jour
firmware sans fil (OTA) des deux boîtiers du système :

- **Initiator** (« la veste ») : module DWM3001C portant le moteur de règles,
  le BLE, la boîte noire et le ranging UWB côté maître.
- **Responder** (« le boîtier de tir ») : module DWM3001C portant la chaîne
  pyrotechnique, le buzzer et le ranging UWB côté esclave. Il ne fait **pas**
  de BLE en fonctionnement normal.

### 1.2 Exigences de haut niveau

| ID | Exigence |
|----|----------|
| EXG-01 | Mettre à jour le firmware applicatif des deux boîtiers **sans aucun outil filaire** (ni J-Link, ni UART), depuis un simple navigateur web. |
| EXG-02 | Toute image acceptée par un boîtier doit être **signée cryptographiquement** par la clé privée du projet. |
| EXG-03 | Un transfert interrompu (déconnexion, coupure batterie) doit être **récupérable sans fil**, sans jamais brick definitif du boîtier. |
| EXG-04 | Les données persistées (nom BLE, règle d'armement, slots boîte noire) doivent **survivre** à une mise à jour. |
| EXG-05 | Anti-rollback : un boîtier refuse une version applicative inférieure ou égale à celle installée. |
| EXG-06 | Le responder, dépourvu de BLE applicatif, doit être commandable en mode mise à jour **via la liaison UWB** relayée par l'initiator. |
| EXG-07 | L'interface opérateur est une page web statique hébergée publiquement (HTTPS), utilisable sous Chrome/Edge (desktop et Android). iOS hors périmètre (décision projet). |

### 1.3 Hors périmètre

- Mise à jour du SoftDevice ou du bootloader par OTA (possible avec Secure DFU
  mais non packagé dans ce projet : seule l'application est mise à jour).
- Mise à jour par UART (existe historiquement via
  `tools/dfu/build_secure_bootloader_dwm3001.sh` mais n'est plus le canal
  nominal ; l'UART externe du boîtier GenA est hors service).
- iOS / Safari (Web Bluetooth non supporté).

---

## 2. Architecture générale

### 2.1 Acteurs

```
┌─────────────────────┐   HTTPS    ┌──────────────────────────────┐
│  Portail web OTA     │◄──────────│  GitHub Pages                 │
│  (Chrome/Edge)       │           │  rnicaise.github.io/uwb-ota-  │
│                      │           │  portal/ (repo public)        │
└─────────┬────────────┘           └──────────────────────────────┘
          │ Web Bluetooth (BLE GATT)
          ▼
┌─────────────────────┐   UWB (SS-TWR + relay bits)   ┌────────────────────┐
│  INITIATOR (veste)   │◄─────────────────────────────►│  RESPONDER (tir)    │
│  app: adv "UWB"      │     commande RESP,DFU          │  pas de BLE en app  │
│  DFU:  adv "UWBR_DFU"│     (fire code 3, 200 polls)   │  DFU: adv "TIR_DFU" │
└─────────────────────┘                                └────────────────────┘
```

### 2.2 Composants logiciels

| Composant | Rôle | Localisation |
|-----------|------|--------------|
| Bootloader Secure DFU BLE (initiator) | Réception et validation des images, adv `UWBR_DFU` | build/dfu_bootloader_ble_dwm3001/ (généré) |
| Bootloader Secure DFU BLE (responder) | Idem, adv `TIR_DFU` | build/dfu_bootloader_ble_tir/ (généré) |
| Script de build bootloader | Patch du SDK Nordic + compilation | [tools/dfu/build_secure_bootloader_ble_dwm3001.sh](../tools/dfu/build_secure_bootloader_ble_dwm3001.sh) |
| Script de packaging | Génération du zip DFU signé | [tools/dfu/make_dfu_package.sh](../tools/dfu/make_dfu_package.sh) |
| Portail web | UI opérateur + client Secure DFU en JavaScript pur | [webapp/index.html](../webapp/index.html) |
| App initiator | Commandes `BOOT,DFU` / `RESP,DFU`, GPREGRET | [src/initiator/main_initiator.c](../src/initiator/main_initiator.c) |
| App responder | Réception du relais DFU UWB, `BOOT,DFU` UART | [src/responder/main_responder.c](../src/responder/main_responder.c) |
| Clé de signature | ECDSA P-256, **privée, jamais committée** | secrets/dfu_private.pem (gitignored) |
| Référence Python (debug) | Client DFU bleak (MTU 247, 8,9 Ko/s) | tools/dfu/ble_dfu_upload.py |

---

## 3. Cartographie mémoire flash (nRF52833, 512 Ko)

Les deux rôles OTA-ables utilisent le **même layout** (défini par le preset
CMake avec `UWB_BLE_DFU_APP_LAYOUT`) :

| Plage | Taille | Contenu |
|-------|--------|---------|
| 0x00000 – 0x00FFF | 4 Ko | MBR (Master Boot Record Nordic) |
| 0x01000 – 0x1BFFF | 108 Ko | SoftDevice S113 v7.2.0 |
| 0x1C000 – 0x58FFF | 244 Ko | **Application** (initiator) — fin réduite pour la boîte noire |
| 0x1C000 – 0x76FFF | 364 Ko | **Application** (responder, FLASH_SIZE 0x5B000) |
| 0x59000 – 0x76FFF | 120 Ko | Boîte noire : 3 slots × 40 Ko (initiator uniquement) |
| 0x77000 – 0x77FFF | 4 Ko | Settings persistants applicatifs (nom, règle, seq) |
| 0x78000 – 0x7DFFF | 24 Ko | **Bootloader Secure DFU BLE** |
| 0x7E000 – 0x7EFFF | 4 Ko | MBR parameters page |
| 0x7F000 – 0x7FFFF | 4 Ko | **Bootloader settings** (CRC app, versions, bank state) |

Contraintes associées :

- CONT-01 : l'application est linkée à 0x1C000 avec RAM décalée à 0x20002608
  (réservation SoftDevice).
- CONT-02 : la taille binaire de l'app ne doit jamais dépasser sa plage, sinon
  le DFU single-bank écrase la boîte noire / les settings. Surveiller le
  pourcentage flash au link (actuel : ~85 % de 244 Ko côté initiator).
- CONT-03 : le DFU **ne touche pas** les pages 0x59000–0x77FFF (slots + settings)
  tant que l'app reste sous sa limite → EXG-04 satisfaite par construction.
- CONT-04 : l'app initiator contient une ancre linker factice
  `.sdh_soc_observers` (dans le responder : `main_responder.c` sous
  `#ifdef UWB_BLE_DFU_APP_LAYOUT`) sans quoi le link échoue sur ce layout.
- CONT-05 : la version applicative installée est lisible par l'app elle-même
  dans les bootloader settings (0x7F000, mot d'index 2) — c'est ce que renvoie
  `CFG,GET_FW`.

---

## 4. Bootloader Secure DFU BLE

### 4.1 Base et génération

- Base : exemple Nordic `examples/dfu/secure_bootloader/pca10100_s113_ble`
  du nRF5 SDK 17.1.0, compilé hard-float avec micro-ecc (buildé à la demande).
- Script : `tools/dfu/build_secure_bootloader_ble_dwm3001.sh`, paramétrable :
  - `DFU_BL_WORK_DIR` : répertoire de build (défaut
    `build/dfu_bootloader_ble_dwm3001`).
  - `DFU_BLE_ADV_NAME` : nom d'advertising (défaut `UWBR_DFU` ; responder :
    `TIR_DFU` avec `DFU_BL_WORK_DIR=build/dfu_bootloader_ble_tir`).
  - `DFU_PRIVATE_KEY` : chemin de la clé (défaut `secrets/dfu_private.pem`,
    générée automatiquement si absente).
- La **clé publique** est régénérée à chaque build
  (`nrfutil nrf5sdk-tools keys display --key pk --format code`) et compilée
  dans le bootloader → changer de clé implique un re-flash J-Link du
  bootloader.

### 4.2 Patches appliqués au SDK (exigences spécifiques projet)

| ID | Patch | Justification |
|----|-------|---------------|
| BL-01 | `nrf_dfu_ble.c` : suppression de `addr.addr[0] += 1` | Le bootloader garde la **même adresse GAP** que l'application → la page web peut se reconnecter silencieusement (`device.gatt.connect()`) sans second sélecteur Bluetooth. |
| BL-02 | `NRF_SDH_BLE_SERVICE_CHANGED = 1` (bootloader **et** app) | Obligatoire avec BL-01 : force les hôtes (macOS surtout) à invalider leur cache GATT quand les services changent entre app (NUS) et bootloader (0xFE59). |
| BL-03 | `NRF_BL_DFU_ENTER_METHOD_BUTTON = 0` | Pas de bouton accessible sur le terrain : l'entrée en DFU se fait exclusivement par GPREGRET. |
| BL-04 | `NRF_BL_DFU_INACTIVITY_TIMEOUT_MS = 120000` | 2 min d'inactivité en mode DFU → reboot vers l'app (si valide). Laisse le temps à l'opérateur de choisir le zip. |
| BL-05 | `NRF_DFU_BLE_ADV_NAME` paramétrable | Distinguer visuellement veste (`UWBR_DFU`) et boîtier de tir (`TIR_DFU`) dans le sélecteur Bluetooth. |
| BL-06 | Board custom (LED P0.14), `-Wno-array-bounds` | Compatibilité DWM3001C + GCC récent. |

### 4.3 Conditions d'entrée en mode DFU

Le bootloader démarre (au lieu de l'app) si **l'une** des conditions est vraie :

1. **GPREGRET == 0xB1** (`BOOTLOADER_DFU_START`) : posé par l'application sur
   commande `BOOT,DFU` (ou relais UWB côté responder), suivi d'un reset.
   - Avec SoftDevice actif (initiator) : `sd_power_gpregret_clr(0, 0xFF)` puis
     `sd_power_gpregret_set(0, 0xB1)` — **jamais** d'écriture directe
     `NRF_POWER->GPREGRET` sous SoftDevice (registre protégé → trap MWU).
   - Sans SoftDevice (responder en fonctionnement, pas de SD actif) :
     écriture directe `NRF_POWER->GPREGRET = 0xB1`.
2. **Application invalide** : le CRC de l'app (stocké dans les bootloader
   settings, mode `VALIDATE_GENERATED_CRC`) ne correspond pas au contenu
   flash. Cas typique : transfert DFU interrompu (single-bank → app à moitié
   écrite). Le bootloader reste alors en DFU **indéfiniment** (le timeout
   BL-04 ne s'applique que si une app valide existe) → EXG-03.

### 4.4 Comportement en mode DFU

- Advertising connectable sous le nom configuré, **même adresse GAP que l'app**
  (BL-01).
- Services GATT exposés : Secure DFU Service `0xFE59` uniquement, avec :
  - Control Point `8ec90001-f315-4f60-9fb8-838830daea50` (write + notify) ;
  - Packet `8ec90002-f315-4f60-9fb8-838830daea50` (write without response).
- Après une mise à jour réussie : activation de la nouvelle image, mise à jour
  des bootloader settings (CRC + version), reboot sur l'app.
- Après 120 s sans activité et app valide : reboot sur l'app.

---

## 5. Format du paquet de mise à jour

### 5.1 Génération

Commande de référence (wrapper `tools/dfu/make_dfu_package.sh`) :

```bash
DFU_SD_REQ=0x102 tools/dfu/make_dfu_package.sh \
  build/<preset>/uwb_<role>_gena.hex \
  secrets/dfu_private.pem \
  build/dfu_packages/<role>_gena_ble_v<N>.zip \
  <N>
```

Paramètres encodés dans l'init packet (variables d'env du wrapper) :

| Champ | Valeur | Rôle |
|-------|--------|------|
| `--application-version` | N (croissant strict) | Anti-rollback (EXG-05) : le bootloader refuse N ≤ version installée. |
| `--hw-version` | `DFU_HW_VERSION`, défaut 52 | Identifiant matériel. **Limitation connue** : identique pour les deux rôles → un zip initiator est accepté par un responder (voir §9.3). |
| `--sd-req` | `DFU_SD_REQ`, **0x102 obligatoire** | Firmware ID du S113 7.2.0 présent sur la cible. Un sd-req faux → rejet erreur 0x05. |
| `--app-boot-validation` | `VALIDATE_GENERATED_CRC` | Le bootloader (re)calcule et vérifie le CRC de l'app à chaque boot. |
| `--key-file` | clé privée ECDSA P-256 | Signature de l'init packet (EXG-02). |

### 5.2 Contenu du zip

```
manifest.json          → { "manifest": { "application": { "bin_file", "dat_file" } } }
<app>.bin              → image applicative brute (offset 0x1C000 implicite)
<app>.dat              → init packet protobuf : versions, sd-req, hash SHA-256
                         de l'image, signature ECDSA de l'ensemble
```

- Le zip est produit par nrfutil en mode **Stored** (non compressé) ; le
  portail web gère néanmoins aussi Deflate (via `DecompressionStream`).
- La signature couvre l'init packet (qui contient le hash du .bin) : toute
  altération du binaire ou des métadonnées invalide la signature.

### 5.3 Convention de nommage et registre des versions

- `build/dfu_packages/initiator_gena_ble_v<N>.zip` — versions consommées : ≤ 12.
- `build/dfu_packages/responder_gena_ble_v<N>.zip` — versions consommées : ≤ 2.
- Bundles « first flash » J-Link (MBR + SD + bootloader + settings + app) :
  `<role>_gena_ble_first_flash_v<N>.hex` — voir §8.

Règle : **toute** génération de paquet incrémente N, même pour un binaire
identique (l'anti-rollback interdit de resservir un N).

---

## 6. Portail web OTA

### 6.1 Hébergement et déploiement

- URL : `https://rnicaise.github.io/uwb-ota-portal/` (GitHub Pages, repo public
  `rnicaise/uwb-ota-portal` — HTTPS requis par Web Bluetooth).
- Source de vérité : [webapp/index.html](../webapp/index.html) dans ce repo.
- Déploiement : copie de `webapp/index.html` vers `index.html` à la racine du
  repo portail, commit, push (si 403 : pousser avec
  `git -c credential.helper= -c 'credential.helper=!gh auth git-credential' push`).
- Page 100 % statique, zéro backend : le zip est parsé et poussé **dans le
  navigateur** (unzip minimal + CRC32 + protocole DFU en JavaScript).

### 6.2 Pré-autorisation des services

À la connexion initiale (`requestDevice`), la page demande
`optionalServices: [NUS_SERVICE, DFU_SERVICE]` → le même objet
`BluetoothDevice` est autorisé à parler à l'app (NUS
`6e400001-…`) **et** au bootloader (`0xFE59`) sans nouveau consentement
utilisateur. C'est ce qui rend possible le flux « 1 clic » ci-dessous.

### 6.3 Flux nominal « boîtier connecté » (initiator)

1. Opérateur : sélection du fichier `.zip` → parsing immédiat, affichage
   « Package OK — app X Ko », bouton « Mettre à jour » activé. Zip invalide →
   bouton désactivé + message d'erreur.
2. Clic « Mettre à jour » :
   a. Envoi `BOOT,DFU\n` sur NUS RX (l'échec d'écriture GATT est **toléré** :
      le boîtier peut reset avant l'ACK de l'écriture).
   b. Attente de l'événement `gattserverdisconnected` (garde-fou 5 s).
   c. Boucle de reconnexion silencieuse : 15 tentatives espacées de 1 s sur le
      **même** `BluetoothDevice` (possible grâce à BL-01/même adresse GAP).
   d. Succès → upload (§6.5). Échec des 15 tentatives → repli §6.4.
3. Fin de transfert : « Mise à jour terminée — le boîtier redémarre ». Le
   bootloader valide, écrit les settings, reboot l'app. L'app réapparaît sous
   son nom (`UWB` ou nom custom) après quelques secondes.

### 6.4 Flux « boîtier déjà en DFU » (récupération et responder)

Si aucune connexion app n'existe (ou si la reconnexion silencieuse échoue),
le portail ouvre le sélecteur Bluetooth filtré sur le service `0xFE59` :
l'opérateur choisit `UWBR_DFU` (veste) ou `TIR_DFU` (boîtier de tir).

Ce chemin couvre :
- la **récupération** d'un update interrompu (le boîtier boote en DFU, app
  invalide — utiliser directement « Mettre à jour », **pas** « Se connecter » :
  le bootloader n'expose pas NUS) ;
- la mise à jour du **responder** après relais UWB (§7) ;
- un boîtier resté en DFU pour toute autre raison.

### 6.5 Protocole de transfert (client Secure DFU JavaScript)

Implémentation conforme au Secure DFU BLE Nordic :

1. `startNotifications` sur Control Point.
2. **Set PRN = 0** (op 0x02) : pas de notifications CRC intermédiaires.
3. **Objet init** : CREATE (0x01, type 1, taille du .dat) → écriture du .dat
   par paquets de **20 octets** (write-without-response) → CRC (0x03), comparé
   localement (taille + CRC32) → EXECUTE (0x04) : le bootloader **vérifie la
   signature** ici ; erreur 0x05 = signature/version rejetée (message dédié).
4. **Objet firmware** : SELECT (0x06, type 2) → `max_size` (taille de banque,
   4 Ko typiquement) → boucle par tranches de `max_size` :
   CREATE → data 20 o/paquet → CRC → EXECUTE. Chaque tranche a **3 tentatives**
   (CREATE recommence l'objet côté bootloader, le CRC cumulé `crc32(chunk, crc)`
   garantit la cohérence inter-tranches).
5. Timeout de 10 s par opération de contrôle.

Robustesse spécifique plateformes :

| ID | Mesure | Problème couvert |
|----|--------|------------------|
| WEB-01 | Pacing 5 ms entre chaque paquet de 20 o | macOS/CoreBluetooth perd silencieusement des writes-without-response envoyés trop vite. |
| WEB-02 | Wrapper `gattOp(fn, tries=8)` avec backoff 50 ms × n sur toute opération GATT, retry si message matche `/already in progress|in progress|busy/i` | « GATT operation already in progress » (Web Bluetooth n'autorise qu'une op à la fois ; un WWR en vol fait échouer la suivante sur certains OS). |
| WEB-03 | Retry par tranche (×3) avec re-CREATE | Paquets perdus malgré le pacing. |
| WEB-04 | Paquets fixés à 20 octets | MTU ATT par défaut 23 → 20 octets utiles ; CoreBluetooth **tronque silencieusement** au-delà. |

Performance attendue : ~210 Ko en 1 à 2 min à 20 o/paquet + 5 ms de pacing.
(La référence Python bleak avec MTU 247 fait 24 s ; le portail privilégie la
compatibilité.)

---

## 7. Mise à jour du responder (relais UWB)

Le responder n'a pas de BLE applicatif : l'ordre d'entrer en DFU transite par
la liaison UWB.

### 7.1 Chaîne de commande

```
Portail ──BLE──► Initiator ──(déconnexion)──► fenêtre de tir "code 3"
                                              200 polls UWB consécutifs
                                                      │
                                                      ▼
                                              Responder reçoit le code 3
                                              → GPREGRET = 0xB1 → reset
                                              → bootloader adv "TIR_DFU"
```

1. Portail : bouton « Responder : mode mise à jour » → envoie `RESP,DFU` sur
   NUS, reçoit `ACK,RESP_DFU_FORWARD_ARMED`, puis **se déconnecte
   automatiquement** (`sendThenDisconnect`) avec message guidé.
   Rationale : le ranging (donc le relais) est **en pause** tant que la
   connexion BLE est ouverte — l'ordre ne part qu'après déconnexion.
2. Initiator : arme une fenêtre de tir de **200 polls** avec le fire code 3
   (DFU forward) dans l'octet d'extension du Poll (200 polls ≈ 0,5 s à 400 Hz ;
   large marge contre les polls manqués).
3. Responder : à réception du code 3 → `NRF_POWER->GPREGRET = 0xB1` (pas de
   SoftDevice actif côté app responder → écriture directe autorisée) → reset →
   bootloader → advertising `TIR_DFU`.
4. Portail : l'opérateur sélectionne le zip responder puis « Mettre à jour » →
   flux §6.4 (sélecteur → `TIR_DFU`) → transfert §6.5.
5. Fin : le responder reboote sur sa nouvelle app et reprend le ranging ;
   plus aucun advertising BLE.

### 7.2 Exigences spécifiques

| ID | Exigence |
|----|----------|
| RSP-01 | La fenêtre de relais est de 200 polls minimum (historique : 30 polls = pertes constatées). |
| RSP-02 | Si le responder ne reçoit pas l'ordre (hors de portée, éteint), l'initiator termine sa fenêtre sans effet de bord ; l'opérateur reconnecte et renvoie `RESP,DFU`. |
| RSP-03 | Timeout DFU responder : 120 s sans connexion → reboot app valide (BL-04) ; il faut donc enchaîner la mise à jour dans les 2 min, sinon recommencer. |
| RSP-04 | Le responder accepte aussi `BOOT,DFU` par UART (debug atelier uniquement). |

---

## 8. Première installation (first flash) et re-provisioning J-Link

L'OTA ne s'auto-amorce pas : chaque boîtier reçoit **une fois** par SWD un
bundle complet, régénéré à chaque nouvelle version d'app embarquée :

1. Build du bootloader (avec le bon `DFU_BLE_ADV_NAME`).
2. Génération des **bootloader settings** correspondant à l'app :
   ```bash
   nrfutil nrf5sdk-tools settings generate --family NRF52 \
     --application <app.hex> --application-version <N> \
     --bootloader-version 1 --bl-settings-version 2 \
     --app-boot-validation VALIDATE_GENERATED_CRC --no-backup <settings.hex>
   ```
   (`--no-backup` obligatoire : la copie de backup chevaucherait la MBR
   params page.)
3. Fusion : `mergehex -m s113_nrf52_7.2.0_softdevice.hex <bootloader.hex>
   <settings.hex> <app.hex> -o <first_flash.hex>`.
4. Flash via **JLinkExe** (séquence `erase` / `loadfile` / `r` / `g`) —
   **ne pas utiliser nrfjprog** avec la sonde J-Link EDU Mini (erreur -256
   récurrente de la DLL SEGGER alors que JLinkExe fonctionne).

Règle impérative : à **chaque** flash J-Link d'une nouvelle app, régénérer les
settings (étape 2) — sinon le CRC stocké ne correspond plus et le bootloader
refuse de démarrer l'app (reste en DFU).

Cas nécessitant un re-flash J-Link (les seuls) :
- première installation d'un boîtier neuf ;
- changement de **clé de signature** ;
- changement de **bootloader** (nom d'advertising, timeout, patchs) ;
- flash d'un zip du **mauvais rôle** (voir §9.3) ;
- MBR/SoftDevice corrompus (ex. flash d'un build « pure » linké à 0).

---

## 9. Modes de défaillance et récupération

### 9.1 Matrice des pannes

| # | Scénario | Comportement | Récupération |
|---|----------|--------------|--------------|
| F1 | Déconnexion / coupure pendant le transfert | DFU single-bank : app partiellement écrite → CRC invalide → bootloader reste en DFU **sans timeout** | Relancer « Mettre à jour » → sélecteur → `*_DFU` (§6.4). Sans fil. |
| F2 | Premier transfert échoue « CRC data @0 » | Artefact connu (surtout après restart bluetoothd / 1er upload d'une session) | Relancer une 2ᵉ fois — comportement documenté, pas un bug. |
| F3 | « GATT operation already in progress » | Op GATT concurrente (OS dépendant) | Couvert automatiquement par WEB-02 (retry ×8, backoff). |
| F4 | « No Services matching UUID 0000fe59… » | Cache GATT de l'hôte (macOS) ressert les services de l'app au lieu du bootloader | Fermer l'onglet, power-cycle boîtier, `sudo pkill bluetoothd`, attendre ~5 s, recommencer. Vérifier que le boîtier annonce bien `*_DFU`. |
| F5 | Erreur 0x05 à l'EXECUTE de l'init packet | Signature invalide, version ≤ installée (anti-rollback), ou sd-req faux | Vérifier clé / numéro de version / `DFU_SD_REQ=0x102`. Regénérer le paquet. |
| F6 | `BOOT,DFU` sans effet (le boîtier ne passe pas en DFU) | Connexion BLE fantôme (autre onglet Chrome), ou commande perdue | Fermer tous les onglets, power-cycle, réessayer. |
| F7 | macOS affiche l'ancien nom (`UWBR_DFU` alors que l'app tourne) | Cache de nom CoreBluetooth | Cosmétique — se connecter quand même ; les services exposés font foi. |
| F8 | Zip du mauvais rôle flashé | Image **valide et signée** → bootée → boîtier fonctionnellement inutilisable | **J-Link obligatoire** (§8). Voir mitigation §9.3. |
| F9 | Timeout 120 s en DFU avec app valide | Reboot app, sortie du mode DFU | Renvoyer `BOOT,DFU` / `RESP,DFU`. |
| F10 | Boîtier armé (règle active) | Au boot armé, BLE actif (modèle Vario) mais ranging prioritaire | Désarmer d'abord (`ARM,DISARM`) avant toute mise à jour. |

### 9.2 Garantie anti-brick

Le MBR, le SoftDevice, le bootloader et ses settings ne sont **jamais** écrits
par l'OTA applicatif → quel que soit l'état de l'app, le bootloader reste
atteignable (par GPREGRET ou par app-invalide). Le seul brick « sans fil »
possible est F8 (mauvais rôle), car l'image y est cryptographiquement valide.

### 9.3 Limitation connue : pas de séparation des rôles (amélioration proposée)

État actuel : `--hw-version 52` pour les deux rôles → le bootloader de la
veste accepte un zip responder et inversement (F8).

Proposition (non implémentée, nécessite un re-flash J-Link unique de chaque
boîtier) : `--hw-version 5201` (initiator) / `5202` (responder) + rebuild des
deux bootloaders avec `NRF_DFU_HW_VERSION` correspondant. Un zip du mauvais
rôle serait alors rejeté en erreur 0x05 à l'init packet, **avant** toute
écriture flash.

---

## 10. Sécurité

| ID | Mesure | Détail |
|----|--------|--------|
| SEC-01 | Signature ECDSA P-256 de l'init packet (hash SHA-256 de l'image inclus) | Clé publique compilée dans le bootloader ; clé privée `secrets/dfu_private.pem` **gitignorée**, présente uniquement sur le poste de build. |
| SEC-02 | Anti-rollback | `--application-version` strictement croissant, vérifié par le bootloader. |
| SEC-03 | Validation au boot | `VALIDATE_GENERATED_CRC` : CRC de l'app revérifié à chaque démarrage → une corruption flash est détectée et renvoie en DFU. |
| SEC-04 | Pas de secret côté portail | La page web ne contient que la logique de transport ; un zip non signé/forgé est rejeté par la cible. |
| SEC-05 | Surface d'attaque BLE en DFU | Le mode DFU est non appairé/non chiffré (standard Nordic open DFU) : n'importe qui à portée peut **tenter** un upload, mais seule une image signée passe. Risque résiduel : déni de service local pendant la fenêtre DFU (120 s). Accepté pour ce projet. |
| SEC-06 | Risque de perte de la clé privée | Perte = plus aucune mise à jour OTA possible (re-flash J-Link de tous les boîtiers avec une nouvelle clé). Sauvegarder `secrets/dfu_private.pem` hors du poste de travail. |

---

## 11. Exigences de validation (recette)

Chaque livraison firmware/portail doit repasser les cas suivants :

| ID | Test | Critère de succès |
|----|------|-------------------|
| VAL-01 | OTA nominal initiator (flux 1 clic, §6.3) | Transfert complet, reboot, `CFG,GET_FW` = nouvelle version. |
| VAL-02 | OTA responder via relais UWB (§7) | `ACK,RESP_DFU_FORWARD_ARMED` → `TIR_DFU` visible → transfert → ranging rétabli. |
| VAL-03 | Interruption volontaire à ~50 % du transfert | Boîtier reste en DFU ; reprise via « Mettre à jour » sans J-Link ; version finale correcte. |
| VAL-04 | Anti-rollback | Upload d'un zip de version ≤ installée → rejet erreur 0x05, app intacte. |
| VAL-05 | Zip corrompu (octet modifié dans le .bin) | Rejet (CRC/signature), app intacte. |
| VAL-06 | Persistance des données | Nom BLE custom + règle armée mémorisée + slots boîte noire identiques avant/après OTA (comparer seq max `LOG,LIST`). |
| VAL-07 | Timeout DFU | Boîtier en DFU sans action 120 s → retour app automatique. |
| VAL-08 | Double plateforme | VAL-01 passé sur macOS **et** sur un deuxième OS (Windows ou Android/Chrome). |

---

## 12. Exploitation — aide-mémoire opérateur

**Mettre à jour la veste** : portail → « Se connecter » → choisir `UWB` (ou le
nom custom) → charger le zip → « Mettre à jour » → attendre « terminée ».

**Mettre à jour le boîtier de tir** : veste et boîtier allumés, à portée UWB →
portail → connecter la veste → « Responder : mode mise à jour » (la page se
déconnecte seule) → attendre ~2 s → charger le zip responder → « Mettre à
jour » → sélecteur → `TIR_DFU`.

**Boîtier qui reste en mode DFU** (update raté) : ne PAS cliquer
« Se connecter » — charger le zip → « Mettre à jour » → sélecteur →
`UWBR_DFU`/`TIR_DFU`. Si le 1ᵉʳ essai échoue (« CRC data @0 »), relancer.

**Interdits** :
- Flasher un zip initiator sur le responder ou inversement (vérifier le nom de
  fichier **avant** de cliquer) — irrécupérable sans J-Link.
- Lancer une mise à jour sur un boîtier **armé**.
- Réutiliser un numéro de version déjà émis.
