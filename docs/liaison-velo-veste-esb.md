# Liaison vélo → veste en ESB (firmware 303)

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
| `ESB,STATUS` | veste | `ESB,VESTE,<ON/OFF>,<UP/DOWN>,velo=<id>,rx=,perdus=,evt=,lat_us=,ecart=,derive_ppm=,creneaux=,refus=,err=,autres=` |
| `ESB,STATUS` | vélo | `ESB,VELO,<ON/OFF>,acq=,echecs=,evt=,file=,creneaux=,refus=,err=,lect=` |
| `ESB,ON` / `ESB,OFF` | les deux | `ACK,ESB,ON` / `ACK,ESB,OFF` (non gardé après un redémarrage) |
| `ESB,TEST` | vélo | `ACK,ESB,TEST`, puis un événement `TEST` vers la veste |
| `ESB,SYNC` | veste | voir 3 ; `ERR,ESB_SYNC` tant que l'écart n'est pas connu |
| `ESB,LOCK,<id>` | veste | n'accepte plus que ce vélo (`0` : tous). Non gardé après un redémarrage |
| `ESB,CFG` | vélo | `ESB,CFG,<choc mg>,<frein mg>,<frein ms>,<réarmement ms>` |
| `ESB,CFG,<choc mg>,<frein mg>,<frein ms>,<réarmement ms>` | vélo | `ACK,ESB,CFG,...` (non gardé après un redémarrage) |
| `TIME` | les deux | `TIME,<heure du boîtier>` |

Lignes envoyées sans demande :

- veste : `ESB,LINK,UP,<id du vélo>`, `ESB,LINK,DOWN` (200 ms sans paquet),
  `ESB,EVT,<type>,<n°>,<délai en µs ou -1>,TIR_BLOQUE` ;
- vélo : `ESB,EVT,<type>,<n°>`.

Le délai d'un événement va de la mesure sur le vélo à sa réception par la veste.

La page affiche tout cela dans la carte « Liaison vélo → veste » (firmware 303
et plus).

## 5. Comment c'est construit

| Fichier | Rôle |
|---|---|
| [src/v3/link_esb.c](../src/v3/link_esb.c) | Créneaux radio du SoftDevice, ESB, files entre le rappel radio et la boucle principale |
| [src/v3/link_proto.c](../src/v3/link_proto.c) | Format des paquets, détection côté vélo, recalage des horloges (testé sur Mac) |
| [src/v3/esb/](../src/v3/esb/) | Pilote ESB du SDK, adapté ; régénéré par [tools/esb/patch_nrf_esb.py](../tools/esb/patch_nrf_esb.py) |
| [src/v3/main_v3.c](../src/v3/main_v3.c) | Heure 32 bits, mesures du vélo, réaction de la veste, commandes |

Points techniques :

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

| Sujet | État |
|---|---|
| Compilation, sans avertissement | Fait |
| Paquets, détection, recalage des horloges | Testé sur Mac ([test_link_proto.c](../tools/host_tests/test_link_proto.c)) |
| Carte de la page | Testée sur Mac, page simulée ([portal_link_smoke.js](../tools/host_tests/portal_link_smoke.js)) |
| Veste `MAITRE 6358` en 303 | Mise à jour faite, Bluetooth et commandes OK, créneaux radio obtenus (environ 66 par seconde, aucun refus, aucune erreur), liaison démarrée et en attente du vélo |
| Vélo en 303 | **Pas fait** : le slave n'était pas visible |
| Paquets reçus, pertes, délai des événements, recalage réel | **Pas mesuré** : il faut les deux boîtiers |
| Effet sur le débit des mesures en direct en Bluetooth | Pas mesuré |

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
