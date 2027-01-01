#ifndef ALR_COMMON_LIMITS_H
#define ALR_COMMON_LIMITS_H

/* All limits of the three programs. Do not define a limit in another file. */

#include <stdint.h>

/* Commands and Jobs */
#define ALR_MAX_COMMANDS_PER_CONTROLLER 16U
/* A command ended, but a program that it started keeps the output open. alr waits this time for more
 * output, and reads this number of bytes at most. */
#define ALR_COMMAND_GRACE_MS 300U
#define ALR_COMMAND_GRACE_BYTES 1048576U
/* The start of a process. Windows permits 32767 characters in one command line. */
#define ALR_MAX_COMMAND_LINE_CHARS 32767U
#define ALR_MAX_ENVIRONMENT_CHARS 65536U
#define ALR_MAX_ENVIRONMENT_VARIABLES 4096U
/* Processes of the Target that the search for child processes can see. */
#define ALR_MAX_SCANNED_PROCESSES 16384U
#define ALR_MAX_JOBS_PER_TARGET 32U
#define ALR_MAX_JOB_OUTPUT_BYTES (UINT64_C(64) * 1024 * 1024)
/* Jobs that ended. The oldest one is deleted when a new Job starts. */
#define ALR_MAX_ENDED_JOBS 32U
/* The output of a Job is in files of this size. The first ones are the start of the output, and the last
 * ones are the end. Together they have ALR_MAX_JOB_OUTPUT_BYTES. */
#define ALR_JOB_PART_BYTES 4194304U
#define ALR_JOB_START_PARTS 8U
#define ALR_JOB_END_PARTS 8U
/* What the list shows of the command of a Job. */
#define ALR_MAX_JOB_COMMAND_BYTES 256U
/* The start of a Job holder, and its wait for the first request. */
#define ALR_HOLDER_START_MS 30000U
/* The Target Tool tries again to connect to a Job holder after this time. */
#define ALR_HOLDER_RETRY_MS 200U
/* The holder for the next command starts after the end of the last one, or after this time. */
#define ALR_SPARE_HOLDER_MS 200U
/* Linux: a good start of a process closes its report. After ALR_PROCESS_REPORT_MS, /proc shows if the command started.
 * Without an answer from there, ALR_PROCESS_START_MS is the end. */
#define ALR_PROCESS_REPORT_MS 300U
#define ALR_PROCESS_START_MS 30000U
/* Linux: a command can start one more process while alr stops its processes. So alr searches again. */
#define ALR_KILL_ROUNDS 5U
/* A command that runs longer becomes a Job. */
#define ALR_COMMAND_TO_JOB_SECONDS 120U
#define ALR_MAX_LIMIT_SECONDS 4000000U
/* But not while alr still sends input to it. The input ended, or none came for this time. */
#define ALR_INPUT_QUIET_MS 5000U

/* System data, processes and services. A longer text is cut. The sizes include the null character. */
#define ALR_MAX_SYSTEM_TEXT_BYTES 384U
#define ALR_MAX_COMMAND_TEXT_BYTES 1024U
/* Windows permits 256 characters. */
#define ALR_MAX_SERVICE_NAME_BYTES 257U
#define ALR_MAX_LISTED_SERVICES 4096U
#define ALR_MAX_LISTED_DISKS 256U
/* Linux: one line of systemctl. After a longer one, the list stops with an error. */
#define ALR_MAX_SERVICE_LINE_BYTES 65536U
/* Linux: after this time, a process that ignores SIGTERM gets SIGKILL. */
#define ALR_STOP_PROCESS_MS 5000U
/* Windows: the time for a service to start or to stop. On Linux, systemd has its own limit. */
#define ALR_CHANGE_SERVICE_MS 60000U

/* The process for the operations on files (target/files.h). It ends after this time without work, and the next one sees
 * the new groups and the new login of the person. */
#define ALR_FILES_IDLE_MS 30000U
/* A network drive can stop an operation for a long time. After a cancel, the process gets this time. */
#define ALR_FILES_CANCEL_MS 30000U
/* After the end of its input, the process gets this time to end. Then the Target Tool stops it. */
#define ALR_FILES_END_MS 5000U
/* The processes of one account that did not end yet. With more, no new one starts. */
#define ALR_MAX_ENDING_FILES 4U
/* What one process can write into the log of the Target Tool. */
#define ALR_MAX_FILES_LOG_BYTES 16384U

/* Files. A copy has no size limit. */
#define ALR_MAX_EDIT_FILE_BYTES 16777216U
/* The old text and the new text of an edit together. */
#define ALR_MAX_EDIT_TEXT_BYTES 131072U
/* The path of a file on a Target. ALR_MAX_PATH_BYTES is for the state files. */
#define ALR_MAX_FILE_PATH_BYTES 4096U
/* Copies at the same time on one Target. One Controller can have only a part of them, because its connection can be
 * slow or stop. */
#define ALR_MAX_COPIES 8U
#define ALR_MAX_COPIES_PER_CONTROLLER 4U
/* A copy puts the data on the disk after each part of this size. The disk stops the event loop for that time,
 * so the parts are small. */
#define ALR_COPY_SAVE_BYTES 4194304U
#define ALR_MAX_EXECUTABLE_PATTERNS 16U
/* The hexadecimal characters of a file version. */
#define ALR_FILE_VERSION_CHARS 16U
/* A temporary file needs a name that no other file has. */
#define ALR_TEMPORARY_NAME_TRIES 8
/* The time to put a new file in place while another program, for example a virus scanner, uses the old one. */
#define ALR_REPLACE_MS 2000U

/* Folders. A search goes to this depth at most. Each level keeps one folder open. */
#define ALR_MAX_FOLDER_DEPTH 64U
/* One name in a folder. Windows permits 255 UTF-16 units, and each one has up to 3 bytes in UTF-8. */
#define ALR_MAX_FILE_NAME_CHARS 255U
#define ALR_MAX_FILE_NAME_BYTES 768U
/* Names that the system gives in one call: 4 KB in 64-bit words. */
#define ALR_FOLDER_DATA_WORDS 512U
/* Another program can make new files in a folder that alr just made empty. alr deletes them this number of times. */
#define ALR_DELETE_TRIES 3U
/* Requests that can visit folders at the same time. The others wait. The same rule as for copies. */
#define ALR_MAX_FOLDER_REQUESTS 8U
#define ALR_MAX_FOLDER_REQUESTS_PER_CONTROLLER 4U
/* A longer list of found files or lines stops here. */
#define ALR_MAX_FOUND 100000U
#define ALR_MAX_PATTERN_BYTES 256U
/* The patterns that one pattern with braces means. */
#define ALR_MAX_PATTERNS 32U
#define ALR_MAX_SEARCH_BYTES 1024U
/* The part of a found line that is shown. */
#define ALR_MAX_FOUND_LINE_BYTES 512U
/* A longer line is searched in parts of this size. */
#define ALR_SEARCH_LINE_BYTES 8192U

/* Packets. A smaller packet is not compressed. */
#define ALR_MIN_COMPRESS_BYTES 512U
/* After data that does not compress well, at most this number of packets of the stream is not tried. */
#define ALR_MAX_COMPRESS_SKIP 16U
/* The largest content of one packet. Large data moves in blocks of this size. */
#define ALR_BLOCK_BYTES 16384U
/* Bytes that one side can send on one stream before the other side reads them. */
#define ALR_STREAM_WINDOW_BYTES 131072U
/* Packets that wait for the network on one connection. A new data packet needs ALR_LINK_SPARE_BYTES
 * of free space after it, so that data never blocks the small packets. */
#define ALR_LINK_OUT_BYTES 98304U
#define ALR_LINK_SPARE_BYTES 16384U
/* Commands, and other work at the same time. The connection to a process for the files can have ALR_MAX_REQUESTS. */
#define ALR_MAX_STREAMS_PER_LINK 32U
#define ALR_MAX_RESULT_TEXT_BYTES 512U
#define ALR_MAX_VERSION_BYTES 32U

/* Connections */
/* Each remote command uses three streams, and a fourth one during its start. Each Job uses one. */
#define ALR_MAX_IO 480U
/* The CLI and the holder of a command: a listener with its backlog, some connections, one process. */
#define ALR_SMALL_IO 32U
#define ALR_IO_BUFFER_BYTES 16384U
/* New connections that the operating system can finish before the program asks for them. */
#define ALR_IO_BACKLOG 8U
/* From the start of a connection until both sides can send requests. */
#define ALR_CONNECT_MS 10000U
/* After this time with no packet, a side asks for a sign of life. The answer must come in time. */
#define ALR_QUIET_MS 5000U
#define ALR_ANSWER_MS 10000U
/* Windows: the wait for the report about a canceled transfer. After it, its buffers stay reserved. */
#define ALR_CANCEL_MS 1000U
/* The time to send the last bytes of a connection that stops. */
#define ALR_CLOSE_MS 2000U
/* The longest sleep of an event loop. It limits how late a time limit is found. */
#define ALR_LOOP_MS 500U

/* Target Tool */
#define ALR_DEFAULT_PORT 47820U
#define ALR_MAX_CONTROLLERS 16U
/* Connections that did not show a known key or finish a login. They have their own places. When all are in
 * use, a new connection takes the place of an old one. */
#define ALR_MAX_GUESTS 16U
/* New connections in one pass of the event loop. */
#define ALR_ACCEPTS_PER_PASS 4U
/* From the start of a connection to the Target until its key is known or its login is complete. */
#define ALR_GUEST_MS 5000U
#define ALR_MAX_REQUESTS 128U

/* Updates of the Target Tool */
#define ALR_MAX_PROGRAM_BYTES 67108864U
/* The new version must answer in this time after its start. A slow virus scanner can read it first. */
#define ALR_UPDATE_START_MS 20000U
/* From the last result of the old version until it ends. In this time, new requests get a clear error. */
#define ALR_UPDATE_DRAIN_MS 500U
/* A new version is ready, but commands or changes of data still run. New ones wait for ALR_UPDATE_HOLD_MS, so that
 * short commands that overlap cannot delay the update without end. If a longer command runs, new ones start again for
 * ALR_UPDATE_PAUSE_MS. After ALR_UPDATE_WAIT_SECONDS the update ends, and the next connection tries it again. */
#define ALR_UPDATE_HOLD_MS 10000U
#define ALR_UPDATE_PAUSE_MS 60000U
#define ALR_UPDATE_WAIT_SECONDS 600U
/* The sleep of the event loop while the old version ends. */
#define ALR_UPDATE_POLL_MS 50U
/* After a restart, the Target has the new version, or it refuses the second try and tells why. */
#define ALR_UPDATE_TRIES 2U
/* The Broker tries to connect again in this time. It includes a new version that does not start, and the return
 * to the old one. */
#define ALR_UPDATE_RESTART_MS 60000U
#define ALR_UPDATE_RETRY_MS 200U
/* Why the last update of a Target was not possible. It is a part of the text of a result. */
#define ALR_MAX_UPDATE_PROBLEM_BYTES 256U

/* Names and state files. ALR_MAX_ADDRESS_BYTES includes a port. */
#define ALR_MAX_PATH_BYTES 1024U
#define ALR_MAX_ADDRESS_BYTES 128U
#define ALR_MAX_KEY_FILE_BYTES 16384U
#define ALR_MAX_TRUST_FILE_BYTES 65536U
/* The addresses and the names in the list of known Targets. The file size is sufficient for all of them. */
#define ALR_MAX_KNOWN_LINES 512U
#define ALR_MAX_KNOWN_FILE_BYTES 131072U
#define ALR_MAX_NAME_CHARS 32U
/* An address as text: with a port, and with brackets for IPv6. */
#define ALR_ADDRESS_TEXT_BYTES 144U
#define ALR_TRUST_LOCK_MS 1000U
/* Windows: the time to replace or delete a state file while another program, for example a virus scanner, uses it. */
#define ALR_STATE_FILE_MS 1000U
/* The keys of one list. A full file has fewer. */
#define ALR_MAX_TRUSTED_KEYS 1024U
/* The Controllers whose name and dates are saved. */
#define ALR_MAX_CONTROLLER_DETAILS 200U
/* The last Controller removes the Target Tool. The Target Tool starts the removal after this time, and the
 * Controller waits for its end. */
#define ALR_UNINSTALL_DELAY_SECONDS 3U
#define ALR_UNINSTALL_MS 60000U
/* The removal of a Controller waits for the end of the Jobs that it stops, but not longer. */
#define ALR_REMOVED_JOBS_MS 10000U
#define ALR_MAX_ARGUMENTS 256U
#define ALR_MAX_ARGUMENT_BYTES 65536U

/* TLS. Encrypted bytes that wait in each direction. It has space for one full TLS record. */
#define ALR_TLS_BUFFER_BYTES (UINT64_C(17) * 1024)
/* The certificate of the other side. One with an ML-DSA-65 key has less than 6 KB. */
#define ALR_TLS_MAX_CERTIFICATE_BYTES 16384

/* Tools Password */
#define ALR_MIN_PASSWORD_CHARS 12U
#define ALR_MAX_PASSWORD_CHARS 128U
/* The work for one guess. The Controller does it, so it does not make the Target slow. A Controller
 * refuses a Target that asks for less. */
#define ALR_PASSWORD_ITERATIONS 600000U
#define ALR_MAX_PASSWORD_ITERATIONS 10000000U
#define ALR_SALT_BYTES 16U
#define ALR_MAX_SALT_BYTES 64U
/* One message of a login. */
#define ALR_MAX_LOGIN_BYTES 512U
#define ALR_LOGIN_TRANSCRIPT_BYTES 1024U
#define ALR_MAX_WRONG_PASSWORDS 5U
/* The first wait after too many wrong passwords. Each next wait is longer. */
#define ALR_FIRST_LOCKOUT_SECONDS 60U
#define ALR_MAX_LOCKOUT_SECONDS 86400U
/* Each next wait is two times longer, but not more often than this. So the number of seconds never overflows. */
#define ALR_MAX_LOCKOUT_DOUBLINGS 16U
/* A person can type a password this number of times in one window. */
#define ALR_PASSWORD_TRIES 3
/* The line that a person types. A longer one is not an answer. */
#define ALR_MAX_ANSWER_BYTES 4096U
/* The time that a person has to type the password in the window. */
#define ALR_ASK_PASSWORD_MS 300000U
/* The time for the full setup through SSH. An agent can wait 10 minutes for one command. */
#define ALR_SETUP_MS 540000U
/* The Target, and four options with a value. */
#define ALR_MAX_SETUP_ARGUMENTS 9

/* Broker and log on the Controller */
#define ALR_BROKER_IDLE_SECONDS (30U * 60U)
#define ALR_BROKER_START_MS 10000U
/* The CLI tries again to start the Broker after this time. */
#define ALR_BROKER_RETRY_MS 1000U
#define ALR_BROKER_LOCK_MS 2000U
#define ALR_BROKER_STOP_MS 5000U
#define ALR_MAX_LOCAL_CLIENTS 64U
#define ALR_MAX_TARGETS 16U
#define ALR_MAX_RELAYS 64U
/* The log has one file for each day. A file is deleted this time after its last entry: 30 days. */
#define ALR_LOG_KEEP_SECONDS 2592000U

/* Output of one alr command. stdout and stderr each show this number of first and last bytes. Together
 * they stay below 30000 characters, where the shell tool of an agent can cut the text again. */
#define ALR_OUTPUT_HEAD_BYTES 6000U
#define ALR_OUTPUT_TAIL_BYTES 8000U
/* A file with full output is deleted this time after its last change: 1 day. */
#define ALR_OUTPUT_KEEP_SECONDS 86400U
/* Values in the member "data" of the JSON output. */
#define ALR_MAX_OUTPUT_DATA 16U

#endif
