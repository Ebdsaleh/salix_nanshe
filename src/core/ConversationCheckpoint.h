#ifndef SALIX_NANSHE_CONVERSATION_CHECKPOINT_H
#define SALIX_NANSHE_CONVERSATION_CHECKPOINT_H
#include <core/ConversationHistory.h>
#include <string>
#include <string_view>
namespace nanshe::core {
// Voluntary bounded local conversation checkpoint. CRC detects corruption,
// not malicious tampering or authentication. No IO or autosave in this module.
bool encode_conversation_checkpoint(const ConversationHistory& history,
                                    std::string& output);
bool decode_conversation_checkpoint(std::string_view bytes,
                                    ConversationHistory& output);
} // namespace nanshe::core
#endif
