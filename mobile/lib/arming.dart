// Armement par le GPS, protocole V.01 :
// - armé après 3 s au-dessus de 15 km/h ;
// - désarmé après 10 s sous 8 km/h ;
// - une perte de signal ne change rien.
//
// « Au-dessus pendant 3 s » se compte sur des positions qui se suivent : un
// trou de plus de 2 s entre deux positions remet le compte à zéro, sans
// changer l'état.

class Arming {
  static const double armKmh = 15, armHoldS = 3;
  static const double disarmKmh = 8, disarmHoldS = 10;
  static const double maxGapS = 2;

  bool armed = false;
  double? _lastT, _aboveSince, _belowSince;

  /// Une position : t en secondes, vitesse en km/h (null ou négative :
  /// vitesse inconnue, traitée comme une perte de signal).
  /// Renvoie vrai si l'état change.
  bool update(double t, double? kmh) {
    if (kmh == null || kmh < 0) return false;
    if (_lastT != null && t - _lastT! > maxGapS) {
      _aboveSince = null;
      _belowSince = null;
    }
    _lastT = t;
    if (kmh > armKmh) {
      _aboveSince ??= t;
    } else {
      _aboveSince = null;
    }
    if (kmh < disarmKmh) {
      _belowSince ??= t;
    } else {
      _belowSince = null;
    }
    if (!armed && _aboveSince != null && t - _aboveSince! >= armHoldS) {
      armed = true;
      return true;
    }
    if (armed && _belowSince != null && t - _belowSince! >= disarmHoldS) {
      armed = false;
      return true;
    }
    return false;
  }
}
