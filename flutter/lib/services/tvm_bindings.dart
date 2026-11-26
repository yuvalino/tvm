import 'dart:convert';
import 'dart:ffi';
import 'dart:io' show Platform;
import 'dart:isolate';

import 'package:ffi/ffi.dart';

typedef _OutputCbNative = Void Function(Pointer<Uint8> data, Int32 len);

typedef _StartNative = Int32 Function(
  Pointer<Utf8> libtvmPath,
  Int32 port,
  Pointer<Utf8> password,
  Pointer<Utf8> initrcPath,
  Pointer<Utf8> initrdPath,
  Pointer<NativeFunction<_OutputCbNative>> onOutput,
);
typedef _StartDart = int Function(
  Pointer<Utf8> libtvmPath,
  int port,
  Pointer<Utf8> password,
  Pointer<Utf8> initrcPath,
  Pointer<Utf8> initrdPath,
  Pointer<NativeFunction<_OutputCbNative>> onOutput,
);

typedef _RequestNative = Int32 Function(
  Pointer<Utf8> request,
  Pointer<Utf8> reply,
  Int32 replySize,
);
typedef _RequestDart = int Function(
  Pointer<Utf8> request,
  Pointer<Utf8> reply,
  int replySize,
);

/// A reply from startd (tvm/startd.c): 0 and the result, or an errno number
/// and an optional text.
class StartdReply {
  const StartdReply(this.code, this.text);

  final int code;
  final String text;

  bool get ok => code == 0;

  @override
  String toString() => text.isEmpty ? '$code' : '$code $text';
}

/// One field of a startd request, with its escapes: `\\` for a backslash,
/// `\s` for a space and `\n` for a newline.
String startdField(String field) => field
    .replaceAll('\\', '\\\\')
    .replaceAll(' ', '\\s')
    .replaceAll('\n', '\\n');

// The blocking call, made on a helper isolate: svc-stop waits for the
// service to exit, which must not hold up the UI.
StartdReply _request(String line) {
  final fn = DynamicLibrary.process()
      .lookupFunction<_RequestNative, _RequestDart>('tvm_startd_request');
  const size = 4096;
  final pLine = line.toNativeUtf8();
  final pReply = malloc<Uint8>(size).cast<Utf8>();
  try {
    if (fn(pLine, pReply, size) != 0) {
      return const StartdReply(-1, 'no reply from startd');
    }
    final reply = pReply.toDartString();
    final sp = reply.indexOf(' ');
    final code = int.tryParse(sp < 0 ? reply : reply.substring(0, sp));
    if (code == null) return StartdReply(-1, 'bad reply from startd: $reply');
    return StartdReply(code, sp < 0 ? '' : reply.substring(sp + 1));
  } finally {
    malloc.free(pLine);
    malloc.free(pReply);
  }
}

// Top-level, so the closure sent to the isolate holds the line only.
Future<StartdReply> _requestOnIsolate(String line) =>
    Isolate.run(() => _request(line));

class TvmBindings {
  TvmBindings._();
  static final TvmBindings instance = TvmBindings._();

  DynamicLibrary? _lib;
  _StartDart? _start;
  NativeCallable<_OutputCbNative>? _callback;

  String? loadError;

  bool get isAvailable => _lib != null;

  /// Sink for TVM output. Set by the caller before [start].
  void Function(String)? onOutput;

  void init() {
    try {
      if (!(Platform.isIOS || Platform.isMacOS)) {
        throw UnsupportedError('Unsupported platform: ${Platform.operatingSystem}');
      }
      final lib = DynamicLibrary.process();
      if (!lib.providesSymbol('tvm_app_start')) {
        throw Exception('tvm_app_start not found — tvm_bindings.c may not be linked');
      }
      _lib = lib;
      _start = lib.lookupFunction<_StartNative, _StartDart>('tvm_app_start');
      // .listener runs the callback on this isolate's event loop, so it is
      // safe to touch Dart state / the UI from it.
      _callback = NativeCallable<_OutputCbNative>.listener(_onNativeOutput);
    } catch (e) {
      loadError = e.toString();
      _lib = null;
    }
  }

  // Called (asynchronously) from the native reader thread. `data` is a
  // malloc'd buffer of `len` bytes that we own and must free.
  void _onNativeOutput(Pointer<Uint8> data, int len) {
    try {
      final bytes = data.asTypedList(len);
      final text = utf8.decode(bytes, allowMalformed: true);
      onOutput?.call(text);
    } finally {
      malloc.free(data);
    }
  }

  /// One request to startd, the VM's init task, for its reply. [fields] are
  /// escaped here (see [startdField]).
  Future<StartdReply> request(List<String> fields) {
    if (_lib == null) {
      return Future.value(const StartdReply(-1, 'TVM not loaded'));
    }
    return _requestOnIsolate(fields.map(startdField).join(' '));
  }

  /// Starts TVM. Returns 0 on success.
  int start({
    required String libtvmPath,
    required int port,
    required String password,
    required String initrcPath,
    required String initrdPath,
  }) {
    if (_start == null || _callback == null) return -1;

    final pLib = libtvmPath.toNativeUtf8();
    final pPass = password.toNativeUtf8();
    final pInitrc = initrcPath.toNativeUtf8();
    final pInitrd = initrdPath.toNativeUtf8();
    try {
      return _start!(
        pLib,
        port,
        pPass,
        pInitrc,
        pInitrd,
        _callback!.nativeFunction,
      );
    } finally {
      malloc.free(pLib);
      malloc.free(pPass);
      malloc.free(pInitrc);
      malloc.free(pInitrd);
    }
  }
}
