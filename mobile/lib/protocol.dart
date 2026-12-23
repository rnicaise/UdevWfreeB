// Lecture des lignes envoyées par un boîtier version 3 (firmware 309 et plus).
//
// Trames binaires, une par notification Bluetooth : un caractère, 18 caractères
// base64 et '\n'. Les 13 octets sont le numéro (8 bits) puis ax ay az en mg et
// gx gy gz bruts (int16 petit-boutiste).
//   '#' : mesure du capteur du boîtier connecté (IMU,START)
//   '%' : paquet de la liaison vélo -> veste (ESB,FLUX,ON) : reçu (veste) ou envoyé (vélo)
import 'dart:convert';
import 'dart:typed_data';

const double gyroDpsPerLsb = 500 / 32768;

class Sample {
  final int seq; // numéro 8 bits
  final List<int> v; // ax ay az (mg), gx gy gz (bruts)
  Sample(this.seq, this.v);
}

Sample? decodeFrame(String line) {
  if (line.length != 19) return null;
  Uint8List raw;
  try {
    raw = base64.decode('${line.substring(1)}==');
  } catch (_) {
    return null;
  }
  if (raw.length != 13) return null;
  final bd = ByteData.sublistView(raw);
  return Sample(raw[0], List.generate(6, (k) => bd.getInt16(1 + 2 * k, Endian.little)));
}

/// Déroule un numéro 8 bits : renvoie un indice continu et compte les trous.
class SeqTracker {
  int? _last;
  bool _resume = false;
  int index = -1;
  int received = 0;
  int lost = 0;

  int push(int seq) {
    if (_last == null) {
      index = _resume ? index + 1 : 0;
      _resume = false;
    } else {
      int step = (seq - _last!) & 0xFF;
      if (step == 0) step = 256;
      index += step;
      lost += step - 1;
    }
    _last = seq;
    received++;
    return index;
  }

  /// Après une reconnexion, la numérotation du boîtier repart ailleurs : on
  /// continue l'indice sans compter de pertes (le trou se voit à l'heure).
  void restart() {
    _resume = _last != null || _resume;
    _last = null;
  }

  double get lossPct => received + lost == 0 ? 0 : 100 * lost / (received + lost);
}

/// Découpe le flux Bluetooth en lignes.
class LineSplitter {
  final StringBuffer _buf = StringBuffer();

  List<String> add(List<int> bytes) {
    _buf.write(latin1.decode(bytes, allowInvalid: true));
    final s = _buf.toString();
    final parts = s.split('\n');
    _buf
      ..clear()
      ..write(parts.removeLast());
    return parts.map((p) => p.endsWith('\r') ? p.substring(0, p.length - 1) : p).where((p) => p.isNotEmpty).toList();
  }
}
