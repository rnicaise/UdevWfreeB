// Enregistre une sortie dans un fichier CSV.
//
// Une ligne par donnée, colonnes :
//   t_ms     : heure du téléphone à la réception, en ms depuis le début
//   source   : veste (capteur de la veste), velo (capteur du vélo, reçu par la
//              veste en ESB), evt (événement), gps, boitier (ligne texte du boîtier),
//              app (note de l'application)
//   n        : indice de la mesure (veste : une par période annoncée dans
//              IMU,ON ; vélo : un paquet toutes les 328/32768 s). Un saut = perte.
//   ax..az   : accélération en mg ; gx..gz : rotation en °/s
//   info     : texte (ligne du boîtier, position GPS…)
import 'dart:async';
import 'dart:io';

import 'package:path_provider/path_provider.dart';

import 'protocol.dart';

class Recorder {
  final File file;
  final IOSink _sink;
  final Stopwatch _clock = Stopwatch()..start();
  final DateTime started;

  Recorder._(this.file, this._sink, this.started);

  static Future<Directory> folder() async {
    final dir = Directory('${(await getApplicationDocumentsDirectory()).path}/sorties');
    await dir.create(recursive: true);
    return dir;
  }

  static Future<Recorder> open(String boxName) async {
    final now = DateTime.now();
    String two(int v) => v.toString().padLeft(2, '0');
    final stamp = '${now.year}${two(now.month)}${two(now.day)}_${two(now.hour)}${two(now.minute)}${two(now.second)}';
    final file = File('${(await folder()).path}/sortie_$stamp.csv');
    final sink = file.openWrite();
    sink.writeln('t_ms,source,n,ax_mg,ay_mg,az_mg,gx_dps,gy_dps,gz_dps,info');
    final r = Recorder._(file, sink, now);
    r.note('debut ${now.toIso8601String()} boitier=$boxName');
    return r;
  }

  int get elapsedMs => _clock.elapsedMilliseconds;

  static String _q(String s) => '"${s.replaceAll('"', '""')}"';

  void sample(String source, int n, Sample s) {
    final v = s.v;
    _sink.writeln('$elapsedMs,$source,$n,${v[0]},${v[1]},${v[2]},'
        '${(v[3] * gyroDpsPerLsb).toStringAsFixed(2)},'
        '${(v[4] * gyroDpsPerLsb).toStringAsFixed(2)},'
        '${(v[5] * gyroDpsPerLsb).toStringAsFixed(2)},');
  }

  void text(String source, String info) => _sink.writeln('$elapsedMs,$source,,,,,,,,${_q(info)}');

  void note(String info) => text('app', info);

  Future<void> close() async {
    note('fin ${DateTime.now().toIso8601String()}');
    await _sink.flush();
    await _sink.close();
  }
}
