# Règles de déclenchement V.01 (firmware 311 et plus)

Règles données par Romain le 2026-12-23. Même texte dans l'onglet
« Protocole V.01 » de l'app ([mobile/lib/protocol_v01.dart](../mobile/lib/protocol_v01.dart)).
Code : [src/v3/rules.c](../src/v3/rules.c), testé sur Mac par
[tools/host_tests/test_rules.c](../tools/host_tests/test_rules.c).

**Le tir reste bloqué (décision D1)** : un déclenchement produit une ligne
`DECL,...,TIR_BLOQUE`, et trois bips aigus si la veste est armée. Aucun gonflage.

## Boîtier dos (veste, maître)

Axes : X haut, Y gauche, Z sort du dos (−Z = vers le ventre). Ce sont les axes
mesurés le 2026-12-23 ([axes-capteur-maitre.svg](axes-capteur-maitre.svg)) si la
carte est portée côté composants vers l'extérieur, antenne en haut.
Mesures à 200 par seconde (vérifié : 199,8/s).

Traitement :
- Filtre passe-bas 15 Hz sur le gyro, le vecteur accélération et la norme de l'accélération.
- Verticale up : au départ, up = acc/|acc|. À chaque pas, up += up × ω·dt.
  Recalage vers acc/|acc| (gain 0,5·dt) quand la norme est à moins de 0,25 g de 1 g.
- avant = normalize(Y × up), avec Y = (0, 1, 0). Repli sur −Z si ce vecteur devient trop petit.
- roulis = gyro·avant (+ = vers la droite). bascule = gyro.Y (+ = vers l'avant).
  long = acc·avant (freinage négatif).
- Angles cumulés avec fuite : somme = (somme + vitesse·dt)·exp(−dt/1 s).

Il suffit d'une des 3 règles :
1. **OTB** (`DOS_OTB`) : long < −0,9 g dans les 600 dernières ms, puis bascule > 88 °/s
   et bascule cumulée > 26°, tenues 5 ms.
2. **Low side, appui réduit** (`DOS_LOW_SIDE_REDUIT`) : norme < 0,78 g pendant 210 ms,
   avec roulis > 26 °/s et roulis cumulé > 5° dans le même sens.
3. **Low side, appui très faible** (`DOS_LOW_SIDE_TRES_FAIBLE`) : norme < 0,39 g,
   roulis > 26 °/s et roulis cumulé > 5°, tenus 80 ms.

## Règle de la potence (vélo, slave)

Axes : X avant, Y gauche, Z haut (repère du capteur ; il faut donc monter le
boîtier pour que ce soit vrai). Mesures à 100 par seconde.

- **OTB** (`POTENCE_OTB`) : gyro Y filtré à 15 Hz > 100 °/s (nez qui plonge) et Y
  cumulé (fuite 1 s) > 20°, tenus 10 ms. Elle déclenche directement par la radio :
  le vélo envoie l'événement `OTB_POTENCE` en ESB, la veste le reçoit.
- Dans les roulages simulés, ce cumul n'a jamais dépassé 8,5° (sur les sauts) : marge
  d'un peu plus de 2. Un vrai bunny hop peut plonger plus fort : premier point à
  vérifier sur route.

## Armement GPS (dans l'app, GPS du téléphone)

- Armé après 3 s au-dessus de 15 km/h.
- Désarmé après 10 s sous 8 km/h.
- Une perte de signal ne change rien.

L'app envoie `REGLES,ARME,1` ou `REGLES,ARME,0` à la veste, et le renvoie toutes
les 10 s si la veste ne l'a pas (elle redémarre désarmée). Un interrupteur
« Forcer l'armement » permet l'essai à l'arrêt.

## Choix de mise en œuvre (à valider)

Le texte des règles laisse ces points ouverts ; voici ce qui est codé :

| Point | Choix |
|---|---|
| « Tenu T ms » | condition vraie à chaque mesure, de la première à la courante, pendant au moins T ms |
| Règle 2 | la norme est tenue 210 ms ; le roulis est vérifié à cet instant (pas tenu 210 ms) |
| « Même sens » | règles 2 et 3 : chute à droite ou à gauche (roulis et cumul de même signe) |
| Avant « trop petit » | moins de 0,1 (verticale à moins de 6° de l'axe Y) |
| Filtre 15 Hz | premier ordre (RC), initialisé sur la première mesure |
| Après un déclenchement | la même règle se tait 2 s |
| Désarmé | les règles tournent quand même ; le déclenchement est seulement noté |
| Armé | trois bips aigus sur la veste |
| Armement par le GPS | positions qui se suivent (un trou de plus de 2 s remet le compte à zéro, sans changer l'état) |

## Lignes envoyées par la veste

- `DECL,<règle>,<ARME|DESARME>,<heure boîtier>,<détails>,TIR_BLOQUE`. Détails du
  dos : `bascule`, `bascule_cum`, `roulis`, `roulis_cum` (°/s, °), `long_cg`,
  `norme_cg` (g × 100) au moment du déclenchement. Potence : `evt`, `lat_us`.
- `REGLES,V01,DOS,ARME=<0|1>,decl=,mes=,lect=,up_c=x;y;z` en réponse à `REGLES,STATUS`.

L'app enregistre ces lignes dans le fichier de la sortie (source `evt`), avec les
changements d'armement (source `app`).

## Vérifié / pas vérifié

- Vérifié sur Mac : chaque règle déclenche sur un mouvement simulé, et pas sur des
  vibrations de route simulées (60 s), un mouvement trop court ou trop lent, un
  freinage trop ancien, un cabré.
- Vérifié sur les boîtiers (312) : 199,8 mesures/s pour le dos, aucun déclenchement
  en 30 s au repos, armement confirmé par la veste, liaison vélo intacte (100 paquets/s).
- **Pas vérifié** : un vrai déclenchement sur les boîtiers (mouvement réel), les
  règles sur route, l'app avec les règles sur l'iPhone.
