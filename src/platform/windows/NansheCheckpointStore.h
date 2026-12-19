#ifndef SALIX_NANSHE_CHECKPOINT_STORE_H
#define SALIX_NANSHE_CHECKPOINT_STORE_H
#include <core/ConversationHistory.h>
#include <string>
namespace nanshe::platform::windows {
// Storage is ALWAYS opt-in, in a separate existing private directory
// outside the operator's source root. ID uses safe ASCII basename only;
// CREATE_NEW prevents overwrites and no implicit autosave is performed.
bool checkpoint_storage_allowed(const std::wstring& source_root,
                                const std::wstring& checkpoint_root);
bool save_conversation_checkpoint(const std::wstring& source_root,
                                  const std::wstring& checkpoint_root,
                                  const std::wstring& id,
                                  const nanshe::core::ConversationHistory& history);
bool load_conversation_checkpoint(const std::wstring& source_root,
                                  const std::wstring& checkpoint_root,
                                  const std::wstring& id,
                                  nanshe::core::ConversationHistory& history);
} // namespace nanshe::platform::windows
#endif
