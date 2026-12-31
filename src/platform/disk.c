#include "platform/disk.h"

const char *alr_disk_text(enum alr_disk_status status)
{
    switch (status) {
    case ALR_DISK_OK:
        return "";
    case ALR_DISK_MISSING:
        return "The file or its folder does not exist.";
    case ALR_DISK_DENIED:
        return "The system does not permit this access to the file.";
    case ALR_DISK_BUSY:
        return "Another program uses the file.";
    case ALR_DISK_FULL:
        return "The disk is full.";
    case ALR_DISK_FOLDER:
        return "The path is a folder.";
    case ALR_DISK_SPECIAL:
        return "The path is not a normal file.";
    case ALR_DISK_BAD_PATH:
        return "The path is not correct, or it is too long.";
    case ALR_DISK_RIGHTS:
        return "The new file cannot get the owner and the permissions of the old one. The old file did not change.";
    case ALR_DISK_CHANGED:
        return "The file changed after it was read. Read it again.";
    case ALR_DISK_NAME:
        return "This system does not permit the name.";
    case ALR_DISK_LINK:
        return "There is a link at this place. A copy does not follow links in the destination folder.";
    case ALR_DISK_OTHER_CASE:
        return "The folder has an entry with the same name in other upper and lower case letters.";
    case ALR_DISK_NOT_FOLDER:
        return "The path is not a folder.";
    case ALR_DISK_DEEP:
        return "The folders have too many levels.";
    case ALR_DISK_FAILED:
    default:
        return "The system reported an error for the file.";
    }
}
