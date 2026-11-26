#ifndef TVM_BINDINGS_H
#define TVM_BINDINGS_H

#define TVM_EXPORT __attribute__((visibility("default"), used))

// Called from the reader thread whenever TVM produces output.
// `data` is a heap buffer of `len` bytes that the callee takes ownership
// of and must free() (matches the malloc in the reader thread).
typedef void (*tvm_output_cb)(const char *data, int len);

// Launches the TVM worker + output reader threads. Returns 0 on success.
// Loads libtvm from libtvm_path (Frameworks/libtvm.framework/libtvm), builds the guest environment, and
// boots the VM with the initrd mounted at /tvm and startd (tvm/startd.c) as
// its init task; the services (dropbear on `port`) are started through
// tvm_startd_request. Does not return until the threads are spawned (the
// worker runs for the app's lifetime).
//
// Named tvm_app_start (not tvm_start) because libtvm.dylib exports the
// kernel's tvm_start into the same process and Dart looks this one up by
// name through DynamicLibrary.process().
TVM_EXPORT int tvm_app_start(const char *libtvm_path, int port,
                             const char *password, const char *initrc_path,
                             const char *initrd_path, tvm_output_cb on_output);

// One request to startd and its reply (tvm/startd.c has the protocol):
// writes `request` (a newline is added if missing) and reads the reply line
// into `reply`, NUL-terminated, without the newline. Requests from several
// threads go one at a time. Blocks until startd answers (svc-stop waits for
// the service to exit). Returns 0, or -1 with errno set (no channel yet,
// the channel failed).
TVM_EXPORT int tvm_startd_request(const char *request, char *reply, int reply_size);

#endif
