/* FFmpeg has every transform three times: for floats, for integers and for
 * doubles. No decoder uses the doubles, but their tables would take 8 MB of the
 * memory the menu has. The linker finds this list first and leaves them out. */
const void* const ff_tx_codelet_list_double_c[] = {0};
