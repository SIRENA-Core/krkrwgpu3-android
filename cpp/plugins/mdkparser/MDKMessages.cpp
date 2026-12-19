// The upstream project obtains these strings from a Windows .rc resource.
// Keep the same message indexes while providing a resource-free implementation
// for macOS, iOS, and other platforms supported by AetherKiri.

#include "mdk_compat.h"
#include "MDKMessages.h"

namespace AetherKiri::MDKParser {

namespace {

constexpr const tjs_char *kMessages[NUM_MDK_MESSAGE_MAX] = {
    TJS_N("Comment is not terminated."),
    TJS_N("String, regexp, or octet literal is not terminated."),
    TJS_N("Insufficient memory."),
    TJS_N("Cannot be interpreted as a numeric value."),
    TJS_N("Invalid character '%1'"),
    TJS_N("A numeric value is at the beginning of a line, but it is not "
           "interpreted as a choice due to lack of '.'"),
    TJS_N("Internal error at %1 line %2"),
    TJS_N("'%c' is already registered."),
    TJS_N("'%c' cannot be registered."),
    TJS_N("Redundant parameters."),
    TJS_N("Redundant properties."),
    TJS_N("File description defined in property of '%1' is incorrect. "
           "\".\" must be followed by a string."),
    TJS_N("File description defined in property of '%1' is incorrect. "
           "\"::\" must be followed by a string."),
    TJS_N("Reference defined in property of '%1' is incorrect. "
           "\".\" must be followed by a string."),
    TJS_N("Reference defined in property of '%1' is incorrect. "
           "\"::\" must be followed by a string."),
    TJS_N("Property of '%1' is set to a value other than \"+\". "
           "Cannot be interpreted as a numberic value."),
    TJS_N("Property of '%1' is set to a value other than \"-\". "
           "Cannot be interpreted as a numberic value."),
    TJS_N("'<' is followed by a non-numeric value."),
    TJS_N("'<' is not closed by '>' in tag."),
    TJS_N("'{' is followed by a non-numeric value in tag."),
    TJS_N("'{' is not closed by '}' in tag."),
    TJS_N("'(' is followed by a non-numeric value."),
    TJS_N("'(' is not closed by ')' in tag."),
    TJS_N("$ is followed by values that cannot be interpreted as parameter "
           "names."),
    TJS_N("Text decoration is closed by ']'."),
    TJS_N("Uninterpretable symbol used in tag."),
    TJS_N("@ is followed by a string that cannot be interpreted as a "
           "character name."),
    TJS_N("# is followed by a string that cannot be interpreted as a label."),
    TJS_N("'|' is not found after '*' in a choice."),
    TJS_N("'>' is not followed by an if condition."),
    TJS_N("'>' is followed by an uninterpretable string."),
    TJS_N("'\u300A' does not have '|' in the front, cannot interprete as a "
           "ruby character"),
    TJS_N("'\u300B' is not found after '\u300A', cannot interprete as a ruby "
           "characters."),
    TJS_N("'{' does not have '|' in the front, cannot interprete as text "
           "decoration."),
    TJS_N("':(' is not followed by a image file name, or ')' is missing."),
    TJS_N("':' is not followed by an emoji, or ':' is missing."),
    TJS_N("Unknown syntax."),
    TJS_N("End of file reached with tag unclosed."),
};

} // namespace

ttstr TVPMdkGetText(int num) {
    if(num < 0 || num >= NUM_MDK_MESSAGE_MAX)
        return ttstr(TJS_N("Internal Error."));
    return ttstr(kMessages[num]);
}

} // namespace AetherKiri::MDKParser
