# Liaison vélo → veste en ESB (firmware 303, fonctionne à partir de 307)

État au 2026-12-21. Lot ajouté à la [feuille de route](feuille-de-route-sans-uwb.md).

## 1. Ce que ça fait

Le boîtier vélo (le slave) et le boîtier veste (le maître) se parlent
directement par radio, en ESB (*Enhanced ShockBurst*, protocole radio de Nordic),
en plus du Bluetooth. Les deux restent joignables depuis Chrome pendant ce temps.

- **Le vélo** lit son capteur 100 fois par seconde et envoie à la veste un
  paquet par mesure : ses six axes, son heure, et le dernier événement qu'il a
  reconnu.
- **La veste** écoute, accuse réception, recale les deux horloges et réagit à
  chaque événement nouveau : bip, et ligne `ESB,EVT,...` vers la page.
  **Le tir reste bloqué** (décision D1) : le point d'entrée est
  `link_master_event()` dans [main_v3.c](../src/v3/main_v3.c). C'est là que la
  logique de chute recevra cette donnée en plus.

La liaison démarre seule au démarrage si le rôle est connu.

## 2. Événements reconnus par le vélo

| Événement | Règle (réglable par `ESB,CFG`) | Bip sur la veste |
|---|---|---|
| `TEST` | Demandé à la main (`ESB,TEST` sur le vélo, ou bouton de la page) | un bip aigu |
| `CHOC` | Accélération totale au-delà de 4 g (un seul échantillon suffit) | deux bips |
| `FREIN` | Accélération sans la gravité au-delà de 0,5 g pendant 150 ms | un bip grave long |

Le même événement n'est pas répété avant 500 ms.

Limites, à connaître avant de s'y fier :

- **`FREIN` ne connaît pas le sens.** Le sens du capteur dans le boîtier vélo
  n'est pas encore relevé : la règle voit une accélération forte et tenue, que ce
  soit un freinage, une accélération ou un virage serré. Une fois l'axe avant
  connu, il suffira de ne garder que la composante vers l'arrière.
- **`CHOC` à 100 mesures par seconde** peut manquer un pic très bref. Le capteur
  sature à 8 g.
- **« Roue bloquée » n'est pas mesurable** avec le seul capteur de mouvement. Il
  faut un capteur de rotation de roue (aimant et capteur à effet Hall, ou
  capteur de vitesse du commerce) : une roue qui s'arrête net alors que le
  boîtier décélère moins vite. À prévoir sur le matériel.
- Les seuils sont des valeurs de départ, **pas des valeurs essayées**.

## 3. Horloges

Chaque paquet porte l'heure du vélo au moment de l'émission ; la veste note son
heure à la réception. L'écart entre les deux horloges est le plus petit écart
vu sur 32 paquets (les retards ne font que l'augmenter), recalculé toutes les
0,3 s. La dérive est mesurée sur environ 10 s.

- Les horloges sont celles de chaque boîtier (32768 battements par seconde), sur
  32 bits.
- Les oscillateurs sont de type RC : les deux horloges dérivent l'une par
  rapport à l'autre de quelques centaines de millionièmes (jusqu'à 0,5 ms par
  seconde). D'où le recalcul permanent.
- Précision visée : 0,1 ms. **Testée sur Mac seulement** (signaux simulés,
  erreur maximale 91 µs avec 300 millionièmes de dérive).
- Le délai radio fixe (environ 0,3 ms) est estimé, pas mesuré.

Pour recaler des enregistrements :

- `TIME` sur chaque boîtier donne son heure actuelle ;
- `IMU,ON,<cadence>,<période>,<heure de départ>` : la mesure n° n est prise
  vers *heure de départ + n × période* ;
- `ESB,SYNC` sur la veste donne `SYNC,<heure veste>,<heure vélo au même instant>,<dérive>`.

## 4. Commandes

Toutes passent par le Bluetooth (service série), une par ligne.

| Commande | Boîtier | Réponse |
|---|---|---|
| `ESB,STATUS` | veste | `ESB,VESTE,<ON/OFF>,<UP/DOWN>,velo=<id>,rx=,perdus=,evt=,lat_us=,ecart=,derive_ppm=,creneaux=,refus=,err=,autres=,doublons=` (les doublons sont des paquets renvoyés faute d'accusé : ignorés), puis une ligne de diagnostic `ESB,DBG,...` |
| `ESB,STATUS` | vélo | `ESB,VELO,<ON/OFF>,acq=,echecs=,evt=,file=,creneaux=,refus=,err=,lect=` |
| `ESB,ON` / `ESB,OFF` | les deux | `ACK,ESB,ON` / `ACK,ESB,OFF` (non gardé après un redémarrage) |
| `ESB,TEST` | vélo | `ACK,ESB,TEST`, puis un événement `TEST` vers la veste |
| `ESB,SYNC` | veste | voir 3 ; `ERR,ESB_SYNC` tant que l'écart n'est pas connu |
| `ESB,LOCK,<id>` | veste | n'accepte plus que ce vélo (`0` : tous). Non gardé après un redémarrage |
| `ESB,CFG` | vélo | `ESB,CFG,<choc mg>,<frein mg>,<frein ms>,<réarmement ms>` |
| `ESB,CFG,<choc mg>,<frein mg>,<frein ms>,<réarmement ms>` | vélo | `ACK,ESB,CFG,...` (non gardé après un redémarrage) |
| `ESB,FLUX,ON` / `ESB,FLUX,OFF` | les deux (309) | `ACK,ESB,FLUX,ON` puis une trame `%` par paquet : envoyé (vélo) ou reçu (veste), jusqu'à la déconnexion |
| `TIME` | les deux | `TIME,<heure du boîtier>` |

Lignes envoyées sans demande :

- veste : `ESB,LINK,UP,<id du vélo>`, `ESB,LINK,DOWN` (200 ms sans paquet),
  `ESB,EVT,<type>,<n°>,<délai en µs ou -1>,TIR_BLOQUE` ;
- vélo : `ESB,EVT,<type>,<n°>`.

Le délai d'un événement va de la mesure sur le vélo à sa réception par la veste.

Trame `%` (firmware 309) : même format que les mesures en direct (`#`), soit
`%`, 18 caractères base64 et `\n` ; les 13 octets sont le numéro du paquet
(8 bits), ax ay az en mg, gx gy gz bruts. Un trou dans les numéros côté veste
est un paquet perdu en route.

La page affiche tout cela dans la carte « Liaison vélo → veste » (firmware 303
et plus). À partir du 309, elle demande le flux et trace les 10 dernières
secondes : sur le vélo « Envoyé à la veste », sur la veste « Reçu du vélo », avec
un trait rouge sur le paquet qui porte chaque événement.

## 5. Comment c'est construit

| Fichier | Rôle |
|---|---|
| [src/v3/link_esb.c](../src/v3/link_esb.c) | Créneaux radio du SoftDevice, ESB, files entre le rappel radio et la boucle principale |
| [src/v3/link_proto.c](../src/v3/link_proto.c) | Format des paquets, détection côté vélo, recalage des horloges (testé sur Mac) |
| [src/v3/esb/](../src/v3/esb/) | Pilote ESB du SDK, adapté ; régénéré par [tools/esb/patch_nrf_esb.py](../tools/esb/patch_nrf_esb.py) |
| [src/v3/main_v3.c](../src/v3/main_v3.c) | Heure 32 bits, mesures du vélo, réaction de la veste, commandes |

Points techniques :

- **Deux pièges des créneaux radio, trouvés sur les boîtiers le 2026-12-21** :
  au début de chaque créneau, la radio est **hors tension** (toute écriture
  dans ses registres est ignorée) et ses interruptions RADIO et TIMER0 ne sont
  **pas activées**. `slot_begin()` fait les deux. Sans cela (firmwares 303 à
  306), le vélo n'émettait jamais.
- **Partage de la radio.** Le Bluetooth garde la priorité. L'ESB demande des
  créneaux de 8 ms « au plus tôt » au SoftDevice (*timeslot*), les enchaîne, et
  coupe la radio 0,7 ms avant la fin de chacun. Un créneau refusé est redemandé.
- **Radio.** 2 Mbit/s, canal 76 (2476 MHz : au-dessus du Wi-Fi, sous le canal
  d'annonce 39 du Bluetooth), +4 dBm. Le vélo réessaie 6 fois à 0,5 ms
  d'intervalle ; un paquet sans accusé est abandonné, le suivant porte de toute
  façon le dernier événement.
- **Paquet** de 30 octets : type, numéro, identifiant du vélo, heure d'émission,
  heure de la mesure, numéro, type et heure du dernier événement, six axes.
- **Ressources** : TIMER2 et canaux PPI 10 à 13 (ESB), TIMER0 et RADIO pendant
  les créneaux, RTC2 canal 2 (mesures du vélo), débordement de RTC2 (heure
  32 bits).
- **Faute logicielle** : le boîtier se bloque au lieu de redémarrer ; le chien
  de garde le fait repartir en mode mise à jour, donc toujours joignable.
- **Appairage : il n'y en a pas encore.** Toutes les paires utilisent la même
  adresse radio. Deux paires proches l'une de l'autre se mélangent : la veste
  prend le premier vélo entendu (`ESB,LOCK` pour forcer). À faire avant tout
  essai à plusieurs : adresse propre à chaque paire, gardée en mémoire.
- **Consommation** : la veste écoute en continu entre les échanges Bluetooth
  (environ 6 mA de plus, estimé, non mesuré).

## 6. Ce qui est vérifié

Essai du 2026-12-21, `MAITRE 6358` et `SLAVE B244` en firmware 308, posés côte
à côte, **tous deux connectés au Mac en Bluetooth** pendant la mesure (cas le
moins favorable pour le partage de la radio).

| Sujet | Résultat |
|---|---|
| Événements d'essai du vélo reçus par la veste | **10 sur 10**, bip à chaque fois |
| Délai mesure vélo → réception veste | **1,9 à 11,3 ms** (moyenne 7 ms) |
| Paquets reçus par la veste, sur 20 s | **85 par seconde sur 100** ; 14 % perdus. Un événement n'est pas perdu pour autant : chaque paquet suivant le reporte |
| Créneaux radio obtenus par la veste | 67 par seconde (environ 54 % du temps en écoute) avec le Bluetooth connecté |
| Recalage des horloges | Écart stable, dérive lue entre −11 et −43 millionièmes |
| Paquets, détection, recalage des horloges | Testé sur Mac ([test_link_proto.c](../tools/host_tests/test_link_proto.c)) |
| Carte de la page | Testée sur Mac, page simulée ([portal_link_smoke.js](../tools/host_tests/portal_link_smoke.js)) ; **pas essayée dans Chrome** |

Essai du flux en 309 (mêmes conditions, 13 s, 5 événements d'essai) : le vélo
a copié 100 paquets par seconde sans trou, la veste 84 par seconde (16 %
perdus). Les valeurs sont les mêmes des deux côtés, et chaque événement tombe
sur le même numéro de paquet côté vélo et côté veste. Délais des 5 événements :
3,3 à 9,8 ms.

Firmware 310 (vélo seulement) : un paquet sans accusé est relancé tout de
suite au lieu d'être jeté ; il n'est abandonné que si une mesure plus récente
attend. Mesure sur 40 événements d'essai, les deux boîtiers connectés au Mac :

| | 309 | 310 |
|---|---|---|
| Paquets abandonnés par le vélo | 14 % | **environ 1 %** (58 sur 5 079) |
| Paquets perdus vus par la veste | 14 % | **environ 1,5 %** |
| Délai des événements | 1,8 à 11,4 ms (médiane 6,0) | 2,2 à 11,2 ms (médiane 6,8) |

Des délais de 18 à 21 ms ont été vus dans Chrome en 309 (deux paquets jetés de
suite) ; ils ne sont pas reproduits avec le Mac, et pas vérifiés en 310 dans
Chrome. Nouveau champ `relances=` dans `ESB,VELO`.

Pas mesuré :

- pertes et délai **sans** connexion Bluetooth (cas d'usage réel, sûrement
  meilleur : la veste écoute plus longtemps) ;
- portée, boîtiers portés (corps entre les deux) ;
- précision réelle du recalage des horloges (il faudrait un même choc vu par
  les deux capteurs) ;
- `CHOC` et `FREIN` sur de vrais mouvements ;
- effet sur le débit des mesures en direct en Bluetooth ;
- consommation.

Pistes pour moins de pertes : créneaux plus courts ou prolongés
(*extend*), plus de réessais côté vélo.

## 7. Un capteur vélo simple, sans UWB

Le firmware n'utilise plus la puce UWB (elle dort). Un boîtier vélo n'a besoin
que de : un nRF52 avec Bluetooth, un capteur de mouvement, une alimentation.
Le module DWM3001C (avec la puce UWB) peut donc être remplacé côté vélo par un
module nRF52 seul (par exemple nRF52833 ou nRF52832 en module certifié) et le
même BMI323. Le firmware se reprend presque tel quel ; il faudra :

- un brochage propre à cette carte (capteur, buzzer, LED) ;
- un rôle « vélo » qui ne dépende pas du nom du bootloader ;
- garder le même SoftDevice (S113) et la même clé de signature pour les mises à
  jour ;
- si on veut la roue bloquée, une entrée pour un capteur de roue.

Le choix des composants, le prix et le boîtier sont à étudier : rien n'est
dessiné.
