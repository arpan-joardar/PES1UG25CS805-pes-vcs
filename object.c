// object.c — Content-addressable object store
//
// Every piece of data (file contents, directory listings, commits) is stored
// as an "object" named by its SHA-256 hash. Objects are stored under
// .pes/objects/XX/YYYYYY... where XX is the first two hex characters of the
// hash (directory sharding).
//
// PROVIDED functions: compute_hash, object_path, object_exists, hash_to_hex, hex_to_hash
// TODO functions:     object_write, object_read

#include "pes.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <openssl/evp.h>

// ─── PROVIDED ────────────────────────────────────────────────────────────────

void hash_to_hex(const ObjectID *id, char *hex_out) {
    for (int i = 0; i < HASH_SIZE; i++) {
        sprintf(hex_out + i * 2, "%02x", id->hash[i]);
    }
    hex_out[HASH_HEX_SIZE] = '\0';
}

int hex_to_hash(const char *hex, ObjectID *id_out) {
    if (strlen(hex) < HASH_HEX_SIZE) return -1;
    for (int i = 0; i < HASH_SIZE; i++) {
        unsigned int byte;
        if (sscanf(hex + i * 2, "%2x", &byte) != 1) return -1;
        id_out->hash[i] = (uint8_t)byte;
    }
    return 0;
}

void compute_hash(const void *data, size_t len, ObjectID *id_out) {
    unsigned int hash_len;
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    EVP_DigestInit_ex(ctx, EVP_sha256(), NULL);
    EVP_DigestUpdate(ctx, data, len);
    EVP_DigestFinal_ex(ctx, id_out->hash, &hash_len);
    EVP_MD_CTX_free(ctx);
}

// Get the filesystem path where an object should be stored.
// Format: .pes/objects/XX/YYYYYYYY...
// The first 2 hex chars form the shard directory; the rest is the filename.
void object_path(const ObjectID *id, char *path_out, size_t path_size) {
    char hex[HASH_HEX_SIZE + 1];
    hash_to_hex(id, hex);
    snprintf(path_out, path_size, "%s/%.2s/%s", OBJECTS_DIR, hex, hex + 2);
}

int object_exists(const ObjectID *id) {
    char path[512];
    object_path(id, path, sizeof(path));
    return access(path, F_OK) == 0;
}

static const char *object_type_name(ObjectType type) {
    switch (type) {
        case OBJ_BLOB:   return "blob";
        case OBJ_TREE:   return "tree";
        case OBJ_COMMIT: return "commit";
        default:         return NULL;
    }
}

static int write_all(int fd, const void *buf, size_t len) {
    const uint8_t *ptr = (const uint8_t *)buf;
    while (len > 0) {
        ssize_t written = write(fd, ptr, len);
        if (written < 0) return -1;
        ptr += (size_t)written;
        len -= (size_t)written;
    }
    return 0;
}

// ─── TODO: Implement these ──────────────────────────────────────────────────

// Write an object to the store.
//
// Object format on disk:
//   "<type> <size>\0<data>"
//   where <type> is "blob", "tree", or "commit"
//   and <size> is the decimal string of the data length
//
// Steps:
//   1. Build the full object: header ("blob 16\0") + data
//   2. Compute SHA-256 hash of the FULL object (header + data)
//   3. Check if object already exists (deduplication) — if so, just return success
//   4. Create shard directory (.pes/objects/XX/) if it doesn't exist
//   5. Write to a temporary file in the same shard directory
//   6. fsync() the temporary file to ensure data reaches disk
//   7. rename() the temp file to the final path (atomic on POSIX)
//   8. Open and fsync() the shard directory to persist the rename
//   9. Store the computed hash in *id_out

// HINTS - Useful syscalls and functions for this phase:
//   - sprintf / snprintf : formatting the header string
//   - compute_hash       : hashing the combined header + data
//   - object_exists      : checking for deduplication
//   - mkdir              : creating the shard directory (use mode 0755)
//   - open, write, close : creating and writing to the temp file
//                          (Use O_CREAT | O_WRONLY | O_TRUNC, mode 0644)
//   - fsync              : flushing the file descriptor to disk
//   - rename             : atomically moving the temp file to the final path
//

//
// Returns 0 on success, -1 on error.
int object_write(ObjectType type, const void *data, size_t len, ObjectID *id_out) {
    const char *type_name = object_type_name(type);
    if (!type_name) return -1;

    char header[64];
    int header_len = snprintf(header, sizeof(header), "%s %zu", type_name, len);
    if (header_len < 0 || (size_t)header_len + 1 > sizeof(header)) return -1;

    size_t full_len = (size_t)header_len + 1 + len;
    uint8_t *full = malloc(full_len);
    if (!full) return -1;

    memcpy(full, header, (size_t)header_len);
    full[header_len] = '\0';
    if (len > 0 && data) memcpy(full + header_len + 1, data, len);

    ObjectID id;
    compute_hash(full, full_len, &id);
    if (id_out) *id_out = id;

    if (object_exists(&id)) {
        free(full);
        return 0;
    }

    char hex[HASH_HEX_SIZE + 1];
    char shard_dir[512];
    char final_path[512];
    char tmp_path[1024];
    hash_to_hex(&id, hex);
    snprintf(shard_dir, sizeof(shard_dir), "%s/%.2s", OBJECTS_DIR, hex);
    object_path(&id, final_path, sizeof(final_path));

    if (mkdir(shard_dir, 0755) != 0 && errno != EEXIST) {
        free(full);
        return -1;
    }

    snprintf(tmp_path, sizeof(tmp_path), "%s/.tmp-XXXXXX", shard_dir);
    int fd = mkstemp(tmp_path);
    if (fd < 0) {
        free(full);
        return -1;
    }

    int rc = 0;
    if (fchmod(fd, 0644) != 0 ||
        write_all(fd, full, full_len) != 0 ||
        fsync(fd) != 0) {
        rc = -1;
    }

    if (close(fd) != 0) rc = -1;

    if (rc == 0 && rename(tmp_path, final_path) != 0) {
        rc = -1;
    }

    if (rc == 0) {
        int dir_fd = open(shard_dir, O_RDONLY | O_DIRECTORY);
        if (dir_fd < 0) {
            rc = -1;
        } else {
            if (fsync(dir_fd) != 0) rc = -1;
            if (close(dir_fd) != 0) rc = -1;
        }
    }

    if (rc != 0) unlink(tmp_path);

    free(full);
    return rc;
}

// Read an object from the store.
//
// Steps:
//   1. Build the file path from the hash using object_path()
//   2. Open and read the entire file
//   3. Parse the header to extract the type string and size
//   4. Verify integrity: recompute the SHA-256 of the file contents
//      and compare to the expected hash (from *id). Return -1 if mismatch.
//   5. Set *type_out to the parsed ObjectType
//   6. Allocate a buffer, copy the data portion (after the \0), set *data_out and *len_out
//
// HINTS - Useful syscalls and functions for this phase:
//   - object_path        : getting the target file path
//   - fopen, fread, fseek: reading the file into memory
//   - memchr             : safely finding the '\0' separating header and data
//   - strncmp            : parsing the type string ("blob", "tree", "commit")
//   - compute_hash       : re-hashing the read data for integrity verification
//   - memcmp             : comparing the computed hash against the requested hash
//   - malloc, memcpy     : allocating and returning the extracted data
//
// The caller is responsible for calling free(*data_out).
// Returns 0 on success, -1 on error (file not found, corrupt, etc.).
int object_read(const ObjectID *id, ObjectType *type_out, void **data_out, size_t *len_out) {
    char path[512];
    object_path(id, path, sizeof(path));

    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }

    long file_len_long = ftell(f);
    if (file_len_long < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }

    size_t file_len = (size_t)file_len_long;
    uint8_t *buffer = malloc(file_len > 0 ? file_len : 1);
    if (!buffer) {
        fclose(f);
        return -1;
    }

    if (file_len > 0 && fread(buffer, 1, file_len, f) != file_len) {
        free(buffer);
        fclose(f);
        return -1;
    }
    fclose(f);

    ObjectID actual_id;
    compute_hash(buffer, file_len, &actual_id);
    if (memcmp(actual_id.hash, id->hash, HASH_SIZE) != 0) {
        free(buffer);
        return -1;
    }

    uint8_t *null_byte = memchr(buffer, '\0', file_len);
    if (!null_byte) {
        free(buffer);
        return -1;
    }

    size_t header_len = (size_t)(null_byte - buffer);
    if (header_len == 0 || header_len >= 64) {
        free(buffer);
        return -1;
    }

    char header[64];
    memcpy(header, buffer, header_len);
    header[header_len] = '\0';

    char type_name[16];
    size_t declared_len;
    if (sscanf(header, "%15s %zu", type_name, &declared_len) != 2) {
        free(buffer);
        return -1;
    }

    ObjectType type;
    if (strcmp(type_name, "blob") == 0) {
        type = OBJ_BLOB;
    } else if (strcmp(type_name, "tree") == 0) {
        type = OBJ_TREE;
    } else if (strcmp(type_name, "commit") == 0) {
        type = OBJ_COMMIT;
    } else {
        free(buffer);
        return -1;
    }

    size_t payload_len = file_len - header_len - 1;
    if (declared_len != payload_len) {
        free(buffer);
        return -1;
    }

    uint8_t *payload = malloc(payload_len + 1);
    if (!payload) {
        free(buffer);
        return -1;
    }
    if (payload_len > 0) memcpy(payload, null_byte + 1, payload_len);
    payload[payload_len] = '\0';

    *type_out = type;
    *data_out = payload;
    *len_out = payload_len;

    free(buffer);
    return 0;
}
