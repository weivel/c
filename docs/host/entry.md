# A plugin's entry in C

The one thing a plugin written in C hands its host. The entry in the abstract, which every language offers in its own
form, is the core's `docs/contract/host.md`.

A plugin written in C hands its host one `weivel_c_entry` (`include/weivel/c/host/entry.h`): a size-prefixed struct
holding `activate`, an optional `deactivate` and the plugin's own `data`, and after its first shape the `actions` it
offers, each a `weivel_c_operation` called by name (`include/weivel/c/context/operations.h`), which a host program
calls for an ACTION plan naming no service ([the program doc](../program.md)). Each is a `weivel_c_entry_function`, called
with the plugin's context and a `weivel_c_completion`, and answers at once `WEIVEL_C_ENTRY_DONE`,
`WEIVEL_C_ENTRY_FAILED` with an English reason, or `WEIVEL_C_ENTRY_PENDING`. A pending one finishes later by calling
`weivel_c_completion_finish` exactly once, from any thread. A finish that comes twice, after the plugin was released,
or after the host was destroyed is answered as a value, and a completion stays valid until the host is freed.

`weivel_c_entry_load` reads an entry from a shared library at a path its caller gives, through a
`weivel_c_entry_provider` the library exports under a symbol name its caller gives; the layer has no default name for
either. The host closes that library only when it is freed: code of the plugin's may still run after its release or
the destroy has finished, a finish it makes from inside the library on its own thread among it, and only the free
comes after every call into the layer has returned.

## A plugin's library stays loaded on Linux and macOS

A plugin's library is closed like any other, but on Linux and macOS its code stays in memory until the process ends.
A library may have the system run a function of its own as a thread ends: each Rust library does, through its copy of
Rust's standard library, on every thread that ran the plugin's code and asked which thread it is. glibc does not take
that function back when it unloads the library, so any thread of the host that ended later would run unmapped code and
end the process with SIGSEGV; the threads are the host's, a caller's or the C libraries', and nobody can wait for all of
them. So:

- A plugin stays replaceable while the host runs: a file put in the place of a plugin's is the one loaded next, beside
  the old one, whose memory is not given back. Put it there by a rename.
- A plugin's file written over in place, as `cp` does, can crash the process, even after the host let go of the plugin,
  since the code that is still mapped is that file.
- A path with no `/` is the loader's to search for, and answers the library it found first.
- A plugin replaced together with a helper library of its own gets the old helper, which the system finds by its `SONAME`
  among the loaded libraries. Give each version of the helper a `SONAME` of its own, or link it into the plugin.
- A plugin finds itself, through `dladdr` for one, under a longer name than the path it was loaded by. The loader answers
  a name it knows with the library mapped under it, so the name says which file it is: between the directory, as given,
  and the file name stand 128 bits, the device and then the inode number, 64 each and the highest bit first, `./` for 1
  and `/` for 0. That leads to the same file. A host written in another language that shares the process has to write
  the same name, as Weivel's Rust host does, so that each gets the file that stands there now.
- That name is 128 to 256 characters longer than the path. Where the system takes no name that long, more than 4095
  characters on Linux and 1023 on macOS, the plugin is refused, `WEIVEL_C_STATUS_NOT_A_LIBRARY`, and the failure's
  `reason` says so.
- A file replaced while it is being opened is opened anew, at most 16 times, and then refused with a `reason` too.
- A plugin written in Rust ends the process after about 1000 replacements, since each Rust library keeps one of the 1024
  thread keys a process has.
- On Linux a plugin's exit handlers and its library's destructors run when the process ends, not when the host lets go
  of it, and its statics keep their values from one load of the same file to the next. macOS closes the library, so both
  come as before, and leaves its memory alone; one with thread-local variables it never closes.
- A library without the entry asked for does not stay. One whose provider ran does, whatever it answered.

On Windows the library is unloaded, since the system tells only loaded libraries that a thread ends. A library loaded as
host services is unloaded on every system once its last holder let go ([the libraries doc](libraries.md)), so one written
in Rust, or any other that has the system run its code as a thread ends, has to keep itself loaded.
