// Texte du protocole de déclenchement V.01, affiché dans l'onglet
// « Protocole ». Même contenu que docs/regles-declenchement-v01.md.

const String protocolVersion = 'V.01';

class ProtocolSection {
  final String title;
  final List<String> lines;
  const ProtocolSection(this.title, this.lines);
}

const List<ProtocolSection> protocolV01 = [
  ProtocolSection('Boîtier dos (veste)', [
    'Axes : X haut, Y gauche, Z sort du dos (−Z = vers le ventre).',
    'Mesures à 200 par seconde.',
  ]),
  ProtocolSection('Traitement', [
    'Filtre passe-bas 15 Hz sur le gyro, le vecteur accélération et la norme de l\'accélération.',
    'Verticale up : au départ, up = acc/|acc|. À chaque pas, up += up × ω·dt. Recalage vers acc/|acc| '
        '(gain 0,5·dt) quand la norme est à moins de 0,25 g de 1 g.',
    'avant = normalize(Y × up), avec Y = (0, 1, 0). Repli sur −Z si ce vecteur devient trop petit (moins de 0,1).',
    'roulis = gyro·avant (+ = vers la droite). bascule = gyro.Y (+ = vers l\'avant). long = acc·avant (freinage négatif).',
    'Angles cumulés avec fuite : somme = (somme + vitesse·dt)·exp(−dt/1 s).',
  ]),
  ProtocolSection('Règles du dos — il suffit d\'une des 3', [
    '1. OTB : long < −0,9 g dans les 600 dernières ms, puis bascule > 88 °/s et bascule cumulée > 26°, tenues 5 ms.',
    '2. Low side, appui réduit : norme < 0,78 g pendant 210 ms, avec roulis > 26 °/s et roulis cumulé > 5° '
        'dans le même sens.',
    '3. Low side, appui très faible : norme < 0,39 g, roulis > 26 °/s et roulis cumulé > 5°, tenus 80 ms.',
  ]),
  ProtocolSection('Règle de la potence (vélo)', [
    'Axes : X avant, Y gauche, Z haut. Mesures à 100 par seconde.',
    'OTB : gyro Y filtré à 15 Hz > 100 °/s (nez qui plonge) et Y cumulé (fuite 1 s) > 20°, tenus 10 ms. '
        'Elle déclenche directement, par la radio : le vélo envoie l\'événement à la veste.',
    'Dans les roulages simulés, ce cumul n\'a jamais dépassé 8,5° (sur les sauts) : marge d\'un peu plus de 2. '
        'Un vrai bunny hop peut plonger plus fort : premier point à vérifier sur route.',
  ]),
  ProtocolSection('Armement GPS (téléphone)', [
    'Armé après 3 s au-dessus de 15 km/h.',
    'Désarmé après 10 s sous 8 km/h.',
    'Une perte de signal ne change rien.',
  ]),
  ProtocolSection('Choix de mise en œuvre', [
    '« Tenu T ms » : condition vraie à chaque mesure pendant au moins T ms.',
    'Règle 2 : la norme est tenue 210 ms ; le roulis est vérifié au moment où elle l\'est.',
    'Règles 2 et 3 : chute à droite ou à gauche (roulis et cumul de même signe).',
    'Après un déclenchement, la même règle se tait 2 s.',
    'Les règles tournent toujours. Désarmé, un déclenchement est seulement enregistré. Armé, la veste bipe '
        '(3 bips aigus).',
    'Le tir reste bloqué dans cette version : aucun gonflage.',
    'Tout est noté dans le fichier de la sortie (lignes evt : DECL,<règle>,ARME|DESARME,...).',
  ]),
];
