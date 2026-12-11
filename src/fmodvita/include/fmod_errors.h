/* fmod_errors.h -- FMOD_ErrorString().
 *
 * In the real FMOD SDK this header is a header-only helper, not an export: it is
 * compiled into whatever C/C++ program includes it, and there is no
 * `FMOD_ErrorString` symbol in libfmod.  Celeste never reaches it either --
 * FMOD.Error.String() in the C# bindings is a managed switch over RESULT and is
 * not a P/Invoke (see docs/fmod-abi.md section 7: no [DllImport] names it).
 *
 * It is provided here in the same header-only shape so that native code inside
 * this port (and the launcher) can turn an FMOD_RESULT into text without
 * inventing its own table, and so a C consumer that expects the SDK layout finds
 * what it expects.  The strings are our own wording, not FMOD's.
 */
#ifndef FMODVITA_FMOD_ERRORS_H
#define FMODVITA_FMOD_ERRORS_H

#include "fmod.h"

#ifdef __cplusplus
extern "C" {
#endif

static const char *FMOD_ErrorString(FMOD_RESULT result)
{
    switch (result) {
    case FMOD_OK:                            return "No error.";
    case FMOD_ERR_BADCOMMAND:                return "Wrong call for this object's type.";
    case FMOD_ERR_CHANNEL_ALLOC:             return "No free channels.";
    case FMOD_ERR_CHANNEL_STOLEN:            return "Channel was stolen.";
    case FMOD_ERR_DMA:                       return "DMA failure.";
    case FMOD_ERR_DSP_CONNECTION:            return "Illegal DSP connection.";
    case FMOD_ERR_DSP_DONTPROCESS:           return "DSP returned DONTPROCESS.";
    case FMOD_ERR_DSP_FORMAT:                return "DSP format not supported.";
    case FMOD_ERR_DSP_INUSE:                 return "DSP is already in use.";
    case FMOD_ERR_DSP_NOTFOUND:              return "DSP not found in the network.";
    case FMOD_ERR_DSP_RESERVED:              return "DSP index is reserved.";
    case FMOD_ERR_DSP_SILENCE:               return "DSP returned SILENCE.";
    case FMOD_ERR_DSP_TYPE:                  return "Operation unsupported by this DSP type.";
    case FMOD_ERR_FILE_BAD:                  return "Malformed file.";
    case FMOD_ERR_FILE_COULDNOTSEEK:         return "Could not seek.";
    case FMOD_ERR_FILE_DISKEJECTED:          return "Media was removed.";
    case FMOD_ERR_FILE_EOF:                  return "End of file.";
    case FMOD_ERR_FILE_ENDOFDATA:            return "End of available data.";
    case FMOD_ERR_FILE_NOTFOUND:             return "File not found.";
    case FMOD_ERR_FORMAT:                    return "Unsupported file or audio format.";
    case FMOD_ERR_HEADER_MISMATCH:           return "Header/library version mismatch.";
    case FMOD_ERR_HTTP:                      return "Unspecified HTTP error.";
    case FMOD_ERR_HTTP_ACCESS:               return "HTTP access denied.";
    case FMOD_ERR_HTTP_PROXY_AUTH:           return "HTTP proxy authentication failed.";
    case FMOD_ERR_HTTP_SERVER_ERROR:         return "HTTP server error.";
    case FMOD_ERR_HTTP_TIMEOUT:              return "HTTP timed out.";
    case FMOD_ERR_INITIALIZATION:            return "Initialization failed.";
    case FMOD_ERR_INITIALIZED:               return "Already initialized.";
    case FMOD_ERR_INTERNAL:                  return "Internal error.";
    case FMOD_ERR_INVALID_FLOAT:             return "Invalid float value.";
    case FMOD_ERR_INVALID_HANDLE:            return "Invalid object handle.";
    case FMOD_ERR_INVALID_PARAM:             return "Invalid parameter.";
    case FMOD_ERR_INVALID_POSITION:          return "Invalid position.";
    case FMOD_ERR_INVALID_SPEAKER:           return "Invalid speaker for this mode.";
    case FMOD_ERR_INVALID_SYNCPOINT:         return "Invalid sync point.";
    case FMOD_ERR_INVALID_THREAD:            return "Called from an unsupported thread.";
    case FMOD_ERR_INVALID_VECTOR:            return "Invalid vector.";
    case FMOD_ERR_MAXAUDIBLE:                return "Max audible count reached.";
    case FMOD_ERR_MEMORY:                    return "Out of memory.";
    case FMOD_ERR_MEMORY_CANTPOINT:          return "Cannot point to user memory.";
    case FMOD_ERR_NEEDS3D:                   return "Requires 3D mode.";
    case FMOD_ERR_NEEDSHARDWARE:             return "Requires hardware support.";
    case FMOD_ERR_NET_CONNECT:               return "Could not connect to the host.";
    case FMOD_ERR_NET_SOCKET_ERROR:          return "Socket error.";
    case FMOD_ERR_NET_URL:                   return "Invalid URL.";
    case FMOD_ERR_NET_WOULD_BLOCK:           return "Operation would block.";
    case FMOD_ERR_NOTREADY:                  return "Not ready yet.";
    case FMOD_ERR_OUTPUT_ALLOCATED:          return "Output device already in use.";
    case FMOD_ERR_OUTPUT_CREATEBUFFER:       return "Could not create the output buffer.";
    case FMOD_ERR_OUTPUT_DRIVERCALL:         return "Output driver call failed.";
    case FMOD_ERR_OUTPUT_FORMAT:             return "Unsupported output format.";
    case FMOD_ERR_OUTPUT_INIT:               return "Output initialization failed.";
    case FMOD_ERR_OUTPUT_NODRIVERS:          return "No output drivers available.";
    case FMOD_ERR_PLUGIN:                    return "Plugin error.";
    case FMOD_ERR_PLUGIN_MISSING:            return "Plugin not found.";
    case FMOD_ERR_PLUGIN_RESOURCE:           return "Plugin resource error.";
    case FMOD_ERR_PLUGIN_VERSION:            return "Plugin version mismatch.";
    case FMOD_ERR_RECORD:                    return "Recording error.";
    case FMOD_ERR_REVERB_CHANNELGROUP:       return "Reverb channel group error.";
    case FMOD_ERR_REVERB_INSTANCE:           return "Invalid reverb instance.";
    case FMOD_ERR_SUBSOUNDS:                 return "Subsound count error.";
    case FMOD_ERR_SUBSOUND_ALLOCATED:        return "Subsound already allocated.";
    case FMOD_ERR_SUBSOUND_CANTMOVE:         return "Subsound cannot be moved.";
    case FMOD_ERR_TAGNOTFOUND:               return "Tag not found.";
    case FMOD_ERR_TOOMANYCHANNELS:           return "Too many channels.";
    case FMOD_ERR_TRUNCATED:                 return "Output buffer too small; string was truncated.";
    case FMOD_ERR_UNIMPLEMENTED:             return "Not implemented in this build.";
    case FMOD_ERR_UNINITIALIZED:             return "Not initialized.";
    case FMOD_ERR_UNSUPPORTED:               return "Unsupported operation.";
    case FMOD_ERR_VERSION:                   return "Unsupported file or data version.";
    case FMOD_ERR_EVENT_ALREADY_LOADED:      return "Bank already loaded.";
    case FMOD_ERR_EVENT_LIVEUPDATE_BUSY:     return "Live update is busy.";
    case FMOD_ERR_EVENT_LIVEUPDATE_MISMATCH: return "Live update mismatch.";
    case FMOD_ERR_EVENT_LIVEUPDATE_TIMEOUT:  return "Live update timed out.";
    case FMOD_ERR_EVENT_NOTFOUND:            return "Event not found.";
    case FMOD_ERR_STUDIO_UNINITIALIZED:      return "Studio system not initialized.";
    case FMOD_ERR_STUDIO_NOT_LOADED:         return "Studio bank not loaded.";
    case FMOD_ERR_INVALID_STRING:            return "Invalid string.";
    case FMOD_ERR_ALREADY_LOCKED:            return "Already locked.";
    case FMOD_ERR_NOT_LOCKED:                return "Not locked.";
    case FMOD_ERR_RECORD_DISCONNECTED:       return "Recording device disconnected.";
    case FMOD_ERR_TOOMANYSAMPLES:            return "Too many samples.";
    default:                                 return "Unknown error.";
    }
}

#ifdef __cplusplus
}
#endif
#endif /* FMODVITA_FMOD_ERRORS_H */
