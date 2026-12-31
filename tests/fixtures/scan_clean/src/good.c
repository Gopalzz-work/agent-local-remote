/* A comment can say goto.
 * It's not a finding, and "neither is this. */
#include <stdio.h>
#include "platform/platform.h"

// goto in a line comment
static const char quote = '"';
static const char text[] = "goto \" goto // goto";
static int goto_count;
