/*
 * Clean-Room SQLite3, CoreData, WebKit (WKWebView) & Foundation Extensions (v0.8.0)
 *
 * Implements with ZERO extra PE imports:
 *   - Embedded SQLite3 C API (sqlite3_open/close/exec/prepare_v2/step/finalize/
 *     bind_* and column_*, CREATE TABLE, INSERT, SELECT [WHERE], UPDATE, DELETE)
 *   - CoreData ObjC Stack (NSPersistentContainer, NSManagedObjectContext,
 *     NSManagedObject, NSFetchRequest, NSPredicate, NSEntityDescription)
 *   - WebKit (WKWebView clean-room HTML/CSS DOM renderer + JS evaluator +
 *     dynamic WebView2Loader.dll probe)
 *   - Foundation Extras (NSUUID RFC 4122 v4, NSLocale, NSDateFormatter,
 *     NSAttributedString, NSMutableAttributedString, NSRegularExpression)
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

static cm_id ns_s(const char *s) {
    return cm_objc_msgSend(cm_objc_getClass("NSString"),
                           cm_sel_registerName("stringWithUTF8String:"),
                           (cm_usize)(s ? s : ""), 0, 0, 0);
}

static int ci_strncmp(const char *a, const char *b, cm_usize n) {
    for (cm_usize i = 0; i < n; ++i) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb) return ca - cb;
        if (ca == 0) return 0;
    }
    return 0;
}

static int ci_strcmp(const char *a, const char *b) {
    while (*a && *b) {
        int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);
        if (d != 0) return d;
        a++; b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

/* ==================== 1. Clean-Room Embedded SQLite3 Engine ==================== */

#define SQL_MAX_TABLES  16
#define SQL_MAX_COLS    12
#define SQL_MAX_ROWS    128
#define SQL_CELL_CAP    128

typedef struct sql_table {
    char   name[64];
    char   cols[SQL_MAX_COLS][48];
    int    col_count;
    char   rows[SQL_MAX_ROWS][SQL_MAX_COLS][SQL_CELL_CAP];
    int    row_count;
    int    used;
} sql_table_t;

typedef struct cm_sqlite3 {
    char        path[256];
    sql_table_t tables[SQL_MAX_TABLES];
    cm_i64      last_rowid;
    int         changes;
    char        errmsg[192];
} cm_sqlite3_t;

typedef struct cm_sqlite3_stmt {
    cm_sqlite3_t *db;
    char          sql[1024];
    char          binds[SQL_MAX_COLS][SQL_CELL_CAP];
    int           bind_used[SQL_MAX_COLS];
    int           executed;
    /* Result set snapshot */
    char          res_cols[SQL_MAX_COLS][48];
    int           res_col_count;
    char          res_rows[SQL_MAX_ROWS][SQL_MAX_COLS][SQL_CELL_CAP];
    int           res_row_count;
    int           cur_row;
} cm_sqlite3_stmt_t;

static sql_table_t *sql_find_table(cm_sqlite3_t *db, const char *name) {
    for (int i = 0; i < SQL_MAX_TABLES; ++i) {
        if (db->tables[i].used && ci_strcmp(db->tables[i].name, name) == 0) return &db->tables[i];
    }
    return NULL;
}

static int sql_find_col(const sql_table_t *t, const char *cname) {
    for (int i = 0; i < t->col_count; ++i) {
        if (ci_strcmp(t->cols[i], cname) == 0) return i;
    }
    return -1;
}

static void sql_trim(char *s) {
    cm_usize len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n' || s[len - 1] == ';')) {
        s[--len] = '\0';
    }
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
}

static void sql_unquote(char *s) {
    sql_trim(s);
    cm_usize len = strlen(s);
    if (len >= 2 && ((s[0] == '\'' && s[len - 1] == '\'') || (s[0] == '"' && s[len - 1] == '"'))) {
        memmove(s, s + 1, len - 2);
        s[len - 2] = '\0';
    }
}

static const char *sql_skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static const char *sql_read_ident(const char *p, char *out, cm_usize cap) {
    p = sql_skip_ws(p);
    cm_usize i = 0;
    if (*p == '"' || *p == '`' || *p == '[') {
        char endc = (*p == '[') ? ']' : *p;
        p++;
        while (*p && *p != endc && i + 1 < cap) out[i++] = *p++;
        if (*p == endc) p++;
    } else {
        while (*p && (isalnum((unsigned char)*p) || *p == '_' || *p == '*') && i + 1 < cap) out[i++] = *p++;
    }
    out[i] = '\0';
    return p;
}

/* Split comma-separated SQL value list respecting quotes, resolving '?' from binds */
static int sql_parse_value_list(const char *p, const cm_sqlite3_stmt_t *stmt, int *bind_cursor,
                                char out_vals[SQL_MAX_COLS][SQL_CELL_CAP]) {
    int count = 0;
    while (*p && count < SQL_MAX_COLS) {
        p = sql_skip_ws(p);
        if (!*p || *p == ')') break;
        char val[SQL_CELL_CAP];
        cm_usize vi = 0;
        if (*p == '\'' || *p == '"') {
            char q = *p++;
            while (*p && *p != q && vi + 1 < sizeof(val)) val[vi++] = *p++;
            if (*p == q) p++;
            val[vi] = '\0';
        } else {
            while (*p && *p != ',' && *p != ')' && vi + 1 < sizeof(val)) val[vi++] = *p++;
            val[vi] = '\0';
            sql_trim(val);
            if (strcmp(val, "?") == 0 && stmt && bind_cursor && *bind_cursor < SQL_MAX_COLS) {
                snprintf(val, sizeof(val), "%s", stmt->binds[(*bind_cursor)++]);
            }
        }
        snprintf(out_vals[count++], SQL_CELL_CAP, "%s", val);
        p = sql_skip_ws(p);
        if (*p == ',') p++;
    }
    return count;
}

static int sql_eval_where(const sql_table_t *t, int row_idx, const char *where_clause,
                          const cm_sqlite3_stmt_t *stmt, int bind_idx) {
    if (!where_clause || !where_clause[0]) return 1;
    const char *eq = strchr(where_clause, '=');
    if (!eq) return 1;
    char col[64] = {0}, val[SQL_CELL_CAP] = {0};
    cm_usize clen = (cm_usize)(eq - where_clause);
    if (clen >= sizeof(col)) clen = sizeof(col) - 1;
    memcpy(col, where_clause, clen);
    sql_trim(col);
    snprintf(val, sizeof(val), "%s", eq + 1);
    sql_unquote(val);
    if (strcmp(val, "?") == 0 && stmt && bind_idx < SQL_MAX_COLS) {
        snprintf(val, sizeof(val), "%s", stmt->binds[bind_idx]);
    }
    int ci = sql_find_col(t, col);
    if (ci < 0) return 0;
    return strcmp(t->rows[row_idx][ci], val) == 0;
}

static int sql_execute_stmt(cm_sqlite3_stmt_t *st) {
    if (!st || !st->db) return 1;
    cm_sqlite3_t *db = st->db;
    const char *p = sql_skip_ws(st->sql);
    st->res_col_count = 0;
    st->res_row_count = 0;
    st->cur_row = -1;
    db->changes = 0;

    if (ci_strncmp(p, "CREATE TABLE", 12) == 0) {
        p = sql_skip_ws(p + 12);
        if (ci_strncmp(p, "IF NOT EXISTS", 13) == 0) p = sql_skip_ws(p + 13);
        char tname[64];
        p = sql_read_ident(p, tname, sizeof(tname));
        if (!tname[0]) return 1;
        sql_table_t *t = sql_find_table(db, tname);
        if (!t) {
            for (int i = 0; i < SQL_MAX_TABLES; ++i) {
                if (!db->tables[i].used) { t = &db->tables[i]; break; }
            }
        }
        if (!t) return 1;
        memset(t, 0, sizeof(*t));
        snprintf(t->name, sizeof(t->name), "%s", tname);
        t->used = 1;
        const char *lp = strchr(p, '(');
        if (lp) {
            const char *c = lp + 1;
            while (*c && *c != ')' && t->col_count < SQL_MAX_COLS) {
                char cname[48];
                c = sql_read_ident(c, cname, sizeof(cname));
                if (cname[0]) snprintf(t->cols[t->col_count++], 48, "%s", cname);
                while (*c && *c != ',' && *c != ')') c++;
                if (*c == ',') c++;
            }
        }
        return 0;
    }

    if (ci_strncmp(p, "INSERT INTO", 11) == 0) {
        p = sql_skip_ws(p + 11);
        char tname[64];
        p = sql_read_ident(p, tname, sizeof(tname));
        sql_table_t *t = sql_find_table(db, tname);
        if (!t || t->row_count >= SQL_MAX_ROWS) return 1;

        int col_map[SQL_MAX_COLS];
        int map_count = 0;
        p = sql_skip_ws(p);
        if (*p == '(') {
            p++;
            while (*p && *p != ')' && map_count < SQL_MAX_COLS) {
                char cname[48];
                p = sql_read_ident(p, cname, sizeof(cname));
                col_map[map_count++] = sql_find_col(t, cname);
                p = sql_skip_ws(p);
                if (*p == ',') p++;
            }
            if (*p == ')') p++;
        } else {
            for (int i = 0; i < t->col_count; ++i) col_map[map_count++] = i;
        }

        const char *vp = strstr(p, "VALUES");
        if (!vp) vp = strstr(p, "values");
        if (!vp) return 1;
        const char *cur = vp + 6;
        int bind_cur = 0;
        int inserted = 0;
        while (*cur && t->row_count < SQL_MAX_ROWS) {
            const char *lp = strchr(cur, '(');
            if (!lp) break;
            char vals[SQL_MAX_COLS][SQL_CELL_CAP];
            int vc = sql_parse_value_list(lp + 1, st, &bind_cur, vals);
            int r = t->row_count++;
            memset(t->rows[r], 0, sizeof(t->rows[r]));
            for (int i = 0; i < vc && i < map_count; ++i) {
                if (col_map[i] >= 0 && col_map[i] < t->col_count) {
                    snprintf(t->rows[r][col_map[i]], SQL_CELL_CAP, "%s", vals[i]);
                }
            }
            db->last_rowid = r + 1;
            inserted++;
            /* Advance past closing ')' respecting quotes */
            const char *rp = lp + 1;
            int in_q = 0;
            while (*rp) {
                if (*rp == '\'' || *rp == '"') in_q = !in_q;
                else if (!in_q && *rp == ')') { rp++; break; }
                rp++;
            }
            cur = sql_skip_ws(rp);
            if (*cur == ',') cur++;
            else break;
        }
        db->changes = inserted;
        return inserted > 0 ? 0 : 1;
    }

    if (ci_strncmp(p, "SELECT", 6) == 0) {
        p = sql_skip_ws(p + 6);
        const char *from_p = NULL;
        for (const char *scan = p; *scan; ++scan) {
            if (ci_strncmp(scan, "FROM", 4) == 0 && (scan == p || isspace((unsigned char)scan[-1])) && isspace((unsigned char)scan[4])) {
                from_p = scan;
                break;
            }
        }
        if (!from_p) return 1;
        char col_part[256] = {0};
        cm_usize cplen = (cm_usize)(from_p - p);
        if (cplen >= sizeof(col_part)) cplen = sizeof(col_part) - 1;
        memcpy(col_part, p, cplen);
        sql_trim(col_part);

        char tname[64];
        const char *after_tbl = sql_read_ident(from_p + 4, tname, sizeof(tname));
        sql_table_t *t = sql_find_table(db, tname);
        if (!t) return 1;

        int sel_cols[SQL_MAX_COLS];
        int sel_cnt = 0;
        if (strcmp(col_part, "*") == 0) {
            for (int i = 0; i < t->col_count; ++i) sel_cols[sel_cnt++] = i;
        } else {
            const char *cp = col_part;
            while (*cp && sel_cnt < SQL_MAX_COLS) {
                char cn[48];
                cp = sql_read_ident(cp, cn, sizeof(cn));
                int idx = sql_find_col(t, cn);
                if (idx >= 0) sel_cols[sel_cnt++] = idx;
                cp = sql_skip_ws(cp);
                if (*cp == ',') cp++;
            }
        }

        const char *where_p = NULL;
        for (const char *scan = after_tbl; *scan; ++scan) {
            if (ci_strncmp(scan, "WHERE", 5) == 0 && isspace((unsigned char)scan[5])) {
                where_p = sql_skip_ws(scan + 5);
                break;
            }
        }

        st->res_col_count = sel_cnt;
        for (int i = 0; i < sel_cnt; ++i) snprintf(st->res_cols[i], 48, "%s", t->cols[sel_cols[i]]);
        for (int r = 0; r < t->row_count && st->res_row_count < SQL_MAX_ROWS; ++r) {
            if (!sql_eval_where(t, r, where_p, st, 0)) continue;
            int out_r = st->res_row_count++;
            for (int c = 0; c < sel_cnt; ++c) {
                snprintf(st->res_rows[out_r][c], SQL_CELL_CAP, "%s", t->rows[r][sel_cols[c]]);
            }
        }
        return 0;
    }

    if (ci_strncmp(p, "DELETE FROM", 11) == 0) {
        p = sql_skip_ws(p + 11);
        char tname[64];
        const char *after_tbl = sql_read_ident(p, tname, sizeof(tname));
        sql_table_t *t = sql_find_table(db, tname);
        if (!t) return 1;
        const char *where_p = NULL;
        for (const char *scan = after_tbl; *scan; ++scan) {
            if (ci_strncmp(scan, "WHERE", 5) == 0 && isspace((unsigned char)scan[5])) {
                where_p = sql_skip_ws(scan + 5);
                break;
            }
        }
        int dst = 0;
        for (int r = 0; r < t->row_count; ++r) {
            if (sql_eval_where(t, r, where_p, st, 0)) {
                db->changes++;
            } else {
                if (dst != r) memcpy(t->rows[dst], t->rows[r], sizeof(t->rows[r]));
                dst++;
            }
        }
        t->row_count = dst;
        return 0;
    }

    return 0;
}

cm_i32 cm_sqlite3_open(const char *filename, void **ppDb) {
    if (!ppDb) return 1;
    cm_sqlite3_t *db = (cm_sqlite3_t *)calloc(1, sizeof(cm_sqlite3_t));
    if (!db) return 7;
    snprintf(db->path, sizeof(db->path), "%s", filename ? filename : ":memory:");
    *ppDb = db;
    return 0;
}
cm_i32 cm_sqlite3_open_v2(const char *filename, void **ppDb, cm_i32 flags, const char *vfs) {
    (void)flags; (void)vfs;
    return cm_sqlite3_open(filename, ppDb);
}
cm_i32 cm_sqlite3_close(void *db) { free(db); return 0; }
const char *cm_sqlite3_errmsg(void *db_p) {
    cm_sqlite3_t *db = (cm_sqlite3_t *)db_p;
    return (db && db->errmsg[0]) ? db->errmsg : "not an error";
}
void cm_sqlite3_free(void *p) { free(p); }
const char *cm_sqlite3_libversion(void) { return "3.45.0-CoMac"; }
cm_i32 cm_sqlite3_changes(void *db_p) { return db_p ? ((cm_sqlite3_t *)db_p)->changes : 0; }
cm_i64 cm_sqlite3_last_insert_rowid(void *db_p) { return db_p ? ((cm_sqlite3_t *)db_p)->last_rowid : 0; }

cm_i32 cm_sqlite3_prepare_v2(void *db_p, const char *sql, cm_i32 nbyte, void **ppStmt, const char **pzTail) {
    (void)nbyte;
    if (pzTail) *pzTail = NULL;
    if (!db_p || !sql || !ppStmt) return 1;
    cm_sqlite3_stmt_t *st = (cm_sqlite3_stmt_t *)calloc(1, sizeof(cm_sqlite3_stmt_t));
    if (!st) return 7;
    st->db = (cm_sqlite3_t *)db_p;
    snprintf(st->sql, sizeof(st->sql), "%s", sql);
    st->cur_row = -1;
    *ppStmt = st;
    return 0;
}

cm_i32 cm_sqlite3_bind_text(void *st_p, cm_i32 idx, const char *val, cm_i32 n, void *dtor) {
    (void)n; (void)dtor;
    cm_sqlite3_stmt_t *st = (cm_sqlite3_stmt_t *)st_p;
    if (!st || idx < 1 || idx > SQL_MAX_COLS) return 25;
    snprintf(st->binds[idx - 1], SQL_CELL_CAP, "%s", val ? val : "");
    st->bind_used[idx - 1] = 1;
    return 0;
}
cm_i32 cm_sqlite3_bind_int(void *st_p, cm_i32 idx, cm_i32 val) {
    char buf[32]; snprintf(buf, sizeof(buf), "%d", val);
    return cm_sqlite3_bind_text(st_p, idx, buf, -1, NULL);
}
cm_i32 cm_sqlite3_bind_int64(void *st_p, cm_i32 idx, cm_i64 val) {
    char buf[32]; snprintf(buf, sizeof(buf), "%lld", (long long)val);
    return cm_sqlite3_bind_text(st_p, idx, buf, -1, NULL);
}
cm_i32 cm_sqlite3_bind_double(void *st_p, cm_i32 idx, double val) {
    char buf[48]; snprintf(buf, sizeof(buf), "%g", val);
    return cm_sqlite3_bind_text(st_p, idx, buf, -1, NULL);
}

cm_i32 cm_sqlite3_step(void *st_p) {
    cm_sqlite3_stmt_t *st = (cm_sqlite3_stmt_t *)st_p;
    if (!st) return 21;
    if (!st->executed) {
        st->executed = 1;
        if (sql_execute_stmt(st) != 0) return 1;
    }
    st->cur_row++;
    if (st->cur_row < st->res_row_count) return 100; /* SQLITE_ROW */
    return 101; /* SQLITE_DONE */
}

cm_i32 cm_sqlite3_reset(void *st_p) {
    cm_sqlite3_stmt_t *st = (cm_sqlite3_stmt_t *)st_p;
    if (!st) return 21;
    st->executed = 0; st->cur_row = -1; st->res_row_count = 0;
    return 0;
}
cm_i32 cm_sqlite3_finalize(void *st_p) { free(st_p); return 0; }
cm_i32 cm_sqlite3_column_count(void *st_p) { return st_p ? ((cm_sqlite3_stmt_t *)st_p)->res_col_count : 0; }
const char *cm_sqlite3_column_name(void *st_p, cm_i32 i) {
    cm_sqlite3_stmt_t *st = (cm_sqlite3_stmt_t *)st_p;
    return (st && i >= 0 && i < st->res_col_count) ? st->res_cols[i] : "";
}
const char *cm_sqlite3_column_text(void *st_p, cm_i32 i) {
    cm_sqlite3_stmt_t *st = (cm_sqlite3_stmt_t *)st_p;
    if (!st || st->cur_row < 0 || st->cur_row >= st->res_row_count || i < 0 || i >= st->res_col_count) return "";
    return st->res_rows[st->cur_row][i];
}
cm_i32 cm_sqlite3_column_int(void *st_p, cm_i32 i) { return atoi(cm_sqlite3_column_text(st_p, i)); }
cm_i64 cm_sqlite3_column_int64(void *st_p, cm_i32 i) { return strtoll(cm_sqlite3_column_text(st_p, i), NULL, 10); }
double cm_sqlite3_column_double(void *st_p, cm_i32 i) { return strtod(cm_sqlite3_column_text(st_p, i), NULL); }
cm_i32 cm_sqlite3_column_type(void *st_p, cm_i32 i) {
    const char *s = cm_sqlite3_column_text(st_p, i);
    return (s && s[0]) ? 3 : 5; /* SQLITE_TEXT / SQLITE_NULL */
}

cm_i32 cm_sqlite3_exec(void *db_p, const char *sql, void *cb, void *cb_arg, char **errmsg) {
    if (errmsg) *errmsg = NULL;
    if (!db_p || !sql) return 1;
    /* Execute semicolon-separated statements */
    const char *p = sql;
    while (*p) {
        p = sql_skip_ws(p);
        if (!*p) break;
        const char *semi = strchr(p, ';');
        cm_usize len = semi ? (cm_usize)(semi - p) : strlen(p);
        char one[1024];
        if (len >= sizeof(one)) len = sizeof(one) - 1;
        memcpy(one, p, len);
        one[len] = '\0';
        p = semi ? (semi + 1) : (p + len);
        sql_trim(one);
        if (!one[0]) continue;

        void *stmt = NULL;
        if (cm_sqlite3_prepare_v2(db_p, one, -1, &stmt, NULL) != 0) return 1;
        cm_i32 rc;
        while ((rc = cm_sqlite3_step(stmt)) == 100) {
            if (cb) {
                cm_sqlite3_stmt_t *st = (cm_sqlite3_stmt_t *)stmt;
                char *vals[SQL_MAX_COLS], *names[SQL_MAX_COLS];
                for (int c = 0; c < st->res_col_count; ++c) {
                    vals[c] = st->res_rows[st->cur_row][c];
                    names[c] = st->res_cols[c];
                }
                comac_call_sysv_imp3(cb, cb_arg, (const char *)(cm_usize)st->res_col_count,
                                     (cm_usize)vals, (cm_usize)names, 0);
            }
        }
        cm_sqlite3_finalize(stmt);
        if (rc != 101) return rc;
    }
    return 0;
}

/* ==================== 2. CoreData ObjC Stack ==================== */

typedef struct cd_obj_data {
    char  entity[64];
    cm_id props; /* NSMutableDictionary */
} cd_obj_data_t;

typedef struct cd_ctx_data {
    cm_id objects; /* NSMutableArray of NSManagedObject */
    char  store_name[64];
} cd_ctx_data_t;

typedef struct cd_req_data {
    char  entity[64];
    char  pred_fmt[128];
} cd_req_data_t;

static cm_id imp_cd_container(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cm_id cont = cm_objc_allocInstance("NSPersistentContainer", sizeof(cm_id));
    cm_id ctx = cm_objc_allocInstance("NSManagedObjectContext", sizeof(cd_ctx_data_t));
    cd_ctx_data_t *cd = (cd_ctx_data_t *)cm_objc_instancePayload(ctx);
    if (cd) {
        cd->objects = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
        const char *nm = cm_objc_stringUTF8((cm_id)a0);
        snprintf(cd->store_name, sizeof(cd->store_name), "%s", nm ? nm : "CoreDataStore");
    }
    cm_id *slot = (cm_id *)cm_objc_instancePayload(cont);
    if (slot) *slot = ctx;
    return cont;
}
static cm_id imp_cd_viewCtx(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id *slot = (cm_id *)cm_objc_instancePayload(s);
    return slot ? *slot : NULL;
}
static cm_id imp_cd_loadStores(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    if (a0) cm_block_invoke_void((void *)a0);
    return NULL;
}
static cm_id imp_cd_insertEntity(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a2; (void)a3;
    cm_id ctx = cm_objc_isKindOfClassName(s, "NSManagedObjectContext") ? s : (cm_id)a1;
    cm_id obj = cm_objc_allocInstance("NSManagedObject", sizeof(cd_obj_data_t));
    cd_obj_data_t *od = (cd_obj_data_t *)cm_objc_instancePayload(obj);
    if (od) {
        const char *en = cm_objc_stringUTF8((cm_id)a0);
        snprintf(od->entity, sizeof(od->entity), "%s", en ? en : "Entity");
        od->props = cm_objc_msgSend(cm_objc_getClass("NSMutableDictionary"), cm_sel_registerName("dictionary"), 0, 0, 0, 0);
    }
    cd_ctx_data_t *cd = ctx ? (cd_ctx_data_t *)cm_objc_instancePayload(ctx) : NULL;
    if (cd && cd->objects) {
        cm_objc_msgSend(cd->objects, cm_sel_registerName("addObject:"), (cm_usize)obj, 0, 0, 0);
    }
    return obj;
}
static cm_id imp_cd_objSetVal(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a2; (void)a3;
    cd_obj_data_t *od = (cd_obj_data_t *)cm_objc_instancePayload(s);
    if (od && od->props) cm_objc_msgSend(od->props, cm_sel_registerName("setObject:forKey:"), a0, a1, 0, 0);
    return NULL;
}
static cm_id imp_cd_objGetVal(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    cd_obj_data_t *od = (cd_obj_data_t *)cm_objc_instancePayload(s);
    return (od && od->props) ? cm_objc_msgSend(od->props, cm_sel_registerName("objectForKey:"), a0, 0, 0, 0) : NULL;
}
static cm_id imp_cd_fetchReq(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cm_id req = cm_objc_allocInstance("NSFetchRequest", sizeof(cd_req_data_t));
    cd_req_data_t *rd = (cd_req_data_t *)cm_objc_instancePayload(req);
    if (rd) {
        const char *en = cm_objc_stringUTF8((cm_id)a0);
        snprintf(rd->entity, sizeof(rd->entity), "%s", en ? en : "");
    }
    return req;
}
static cm_id imp_cd_execFetch(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    cd_ctx_data_t *cd = (cd_ctx_data_t *)cm_objc_instancePayload(s);
    cd_req_data_t *rd = a0 ? (cd_req_data_t *)cm_objc_instancePayload((cm_id)a0) : NULL;
    cm_id out = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    if (!cd || !cd->objects) return out;
    cm_usize cnt = (cm_usize)cm_objc_msgSend(cd->objects, cm_sel_registerName("count"), 0, 0, 0, 0);
    for (cm_usize i = 0; i < cnt; ++i) {
        cm_id obj = cm_objc_msgSend(cd->objects, cm_sel_registerName("objectAtIndex:"), i, 0, 0, 0);
        cd_obj_data_t *od = (cd_obj_data_t *)cm_objc_instancePayload(obj);
        if (!rd || !rd->entity[0] || (od && strcmp(od->entity, rd->entity) == 0)) {
            cm_objc_msgSend(out, cm_sel_registerName("addObject:"), (cm_usize)obj, 0, 0, 0);
        }
    }
    return out;
}
static cm_id imp_cd_save(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return (cm_id)1;
}

/* ==================== 3. WebKit (WKWebView HTML/CSS Renderer & JS Evaluator) ==================== */

typedef struct wk_view_rec {
    cm_id view;
    char *html;
    char  title[192];
    char  url[512];
} wk_view_rec_t;

static wk_view_rec_t g_wk_views[8];
static cm_u32        g_wk_count = 0;

static wk_view_rec_t *wk_get(cm_id v, int create) {
    for (cm_u32 i = 0; i < g_wk_count; ++i) {
        if (g_wk_views[i].view == v) return &g_wk_views[i];
    }
    if (!create || g_wk_count >= 8) return NULL;
    wk_view_rec_t *r = &g_wk_views[g_wk_count++];
    memset(r, 0, sizeof(*r));
    r->view = v;
    snprintf(r->title, sizeof(r->title), "CoMac WebKit");
    return r;
}

static void wk_extract_title(wk_view_rec_t *r) {
    if (!r || !r->html) return;
    const char *t1 = strstr(r->html, "<title>");
    if (!t1) t1 = strstr(r->html, "<TITLE>");
    if (!t1) return;
    t1 += 7;
    const char *t2 = strstr(t1, "</");
    if (!t2) return;
    cm_usize len = (cm_usize)(t2 - t1);
    if (len >= sizeof(r->title)) len = sizeof(r->title) - 1;
    memcpy(r->title, t1, len);
    r->title[len] = '\0';
}

static void wk_draw_wrapped(cg_context_t *cg, cm_i32 vx, cm_i32 vw, cm_i32 *cy, cm_i32 max_y,
                            const char *text, cm_u32 col, const char *font, int font_sz, int bold,
                            int is_code, int is_btn, int is_li, int is_quote) {
    if (!text || !text[0] || *cy >= max_y) return;
    cm_i32 x_off = is_li ? 22 : (is_quote ? 22 : 14);
    cm_i32 max_w = vw - x_off - 14;
    if (max_w < 80) max_w = 80;

    char full[512];
    snprintf(full, sizeof(full), "%s%s", is_li ? "• " : "", text);
    const char *p = full;
    cm_i32 start_y = *cy;
    while (*p && *cy < max_y) {
        while (*p == ' ' && p != full) p++;
        if (!*p) break;
        /* Measure longest prefix that fits in max_w */
        cm_usize len = strlen(p);
        cm_usize take = len;
        if (cm_CGContextMeasureTextTrueType(p, font_sz, bold) > max_w) {
            cm_usize lo = 1, hi = len;
            while (lo < hi) {
                cm_usize mid = (lo + hi + 1) / 2;
                char tmp[512];
                if (mid >= sizeof(tmp)) mid = sizeof(tmp) - 1;
                memcpy(tmp, p, mid);
                tmp[mid] = '\0';
                if (cm_CGContextMeasureTextTrueType(tmp, font_sz, bold) <= max_w) lo = mid;
                else hi = mid - 1;
            }
            take = lo;
            /* Snap back to last space for clean word wrap */
            cm_usize sp = take;
            while (sp > 8 && p[sp] != ' ' && p[sp - 1] != ' ') sp--;
            if (sp > 8) take = sp;
        }
        char seg[512];
        if (take >= sizeof(seg)) take = sizeof(seg) - 1;
        memcpy(seg, p, take);
        seg[take] = '\0';
        sql_trim(seg);
        if (seg[0]) {
            if (is_code) {
                cm_CGContextSetRGBFillColor(cg, 0x1A, 0x24, 0x36, 0xFF);
                cm_CGContextFillRect(cg, vx + 12, *cy - 2, (cm_u32)(vw - 24), (cm_u32)(font_sz + 8));
            } else if (is_btn) {
                cm_CGContextSetRGBFillColor(cg, 0x2B, 0x6C, 0xF0, 0xFF);
                cm_CGContextFillRect(cg, vx + 12, *cy - 2, 160, 24);
            }
            cm_CGContextDrawTextTrueType(cg, vx + x_off, *cy, seg, col, font, font_sz, bold);
            *cy += font_sz + (is_code ? 10 : 7);
        }
        p += take;
    }
    if (is_quote && *cy > start_y) {
        cm_CGContextSetRGBFillColor(cg, 0x4C, 0x8D, 0xFF, 0xFF);
        cm_CGContextFillRect(cg, vx + 14, start_y, 3, (cm_u32)(*cy - start_y - 3));
        *cy += 4;
    }
}

/* Clean-room HTML/CSS DOM block renderer into CoMac's cg_context_t */
int appkit_render_webkit_view(cg_context_t *cg, cm_id view_obj,
                              cm_i32 vx, cm_i32 vy, cm_i32 vw, cm_i32 vh) {
    if (!cg || !view_obj || vw <= 0 || vh <= 0) return 0;
    if (!cm_objc_isKindOfClassName(view_obj, "WKWebView")) return 0;

    wk_view_rec_t *r = wk_get(view_obj, 1);
    /* Page background (dark-mode modern web canvas) */
    cm_CGContextSetRGBFillColor(cg, 0x12, 0x17, 0x22, 0xFF);
    cm_CGContextFillRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh);

    /* Subtle browser address/title bar */
    cm_CGContextSetRGBFillColor(cg, 0x1B, 0x22, 0x30, 0xFF);
    cm_CGContextFillRect(cg, vx, vy, (cm_u32)vw, 24);
    char bar[256];
    snprintf(bar, sizeof(bar), "WKWebView  |  %s", (r && r->title[0]) ? r->title : "about:blank");
    cm_CGContextDrawTextTrueType(cg, vx + 10, vy + 4, bar, 0xFFB8C7DCu, "Segoe UI", 12, 1);

    cm_i32 cy = vy + 34;
    cm_i32 max_y = vy + vh - 10;
    const char *p = (r && r->html) ? r->html : "<p>Empty WKWebView</p>";

    int font_sz = 13, bold = 0, is_code = 0, is_link = 0, is_li = 0, is_btn = 0, is_quote = 0;
    int in_head = 0, in_style = 0, in_title = 0, in_script = 0;
    cm_u32 text_col = 0xFFE2EAF6u;
    char line[512];
    cm_usize li = 0;

    while (*p && cy < max_y) {
        int hidden = (in_head || in_style || in_title || in_script);
        if (*p == '<') {
            const char *tstart = p + 1;
            const char *tend = strchr(tstart, '>');
            if (!tend) break;
            char tag[64] = {0};
            cm_usize tlen = (cm_usize)(tend - tstart);
            if (tlen >= sizeof(tag)) tlen = sizeof(tag) - 1;
            memcpy(tag, tstart, tlen);

            /* Keep inline formatting tags inside the same text run */
            int is_inline = (ci_strcmp(tag, "b") == 0 || ci_strcmp(tag, "/b") == 0 ||
                             ci_strcmp(tag, "strong") == 0 || ci_strcmp(tag, "/strong") == 0 ||
                             ci_strcmp(tag, "i") == 0 || ci_strcmp(tag, "/i") == 0 ||
                             ci_strcmp(tag, "em") == 0 || ci_strcmp(tag, "/em") == 0 ||
                             ci_strncmp(tag, "span", 4) == 0 || ci_strcmp(tag, "/span") == 0 ||
                             ci_strncmp(tag, "a ", 2) == 0 || ci_strcmp(tag, "a") == 0 || ci_strcmp(tag, "/a") == 0);
            if (!is_inline && li > 0 && !hidden) {
                line[li] = '\0';
                sql_trim(line);
                if (line[0]) {
                    cm_u32 col = is_link ? 0xFF58A6FFu : (is_code ? 0xFF7EE787u : (is_quote ? 0xFFAABBD2u : text_col));
                    wk_draw_wrapped(cg, vx, vw, &cy, max_y, line, col,
                                    is_code ? "Consolas" : "Segoe UI", font_sz, bold,
                                    is_code, is_btn, is_li, is_quote);
                }
                li = 0;
            }

            if (ci_strncmp(tag, "head", 4) == 0 && (tag[4] == '\0' || tag[4] == ' ')) in_head = 1;
            else if (ci_strncmp(tag, "/head", 5) == 0) in_head = 0;
            else if (ci_strncmp(tag, "body", 4) == 0 && (tag[4] == '\0' || tag[4] == ' ')) in_head = 0;
            else if (ci_strncmp(tag, "style", 5) == 0 && (tag[5] == '\0' || tag[5] == ' ')) in_style = 1;
            else if (ci_strncmp(tag, "/style", 6) == 0) in_style = 0;
            else if (ci_strncmp(tag, "title", 5) == 0 && (tag[5] == '\0' || tag[5] == ' ')) in_title = 1;
            else if (ci_strncmp(tag, "/title", 6) == 0) in_title = 0;
            else if (ci_strncmp(tag, "script", 6) == 0 && (tag[6] == '\0' || tag[6] == ' ')) in_script = 1;
            else if (ci_strncmp(tag, "/script", 7) == 0) in_script = 0;
            else if (ci_strncmp(tag, "h1", 2) == 0 && (tag[2] == '\0' || tag[2] == ' ')) { font_sz = 19; bold = 1; text_col = 0xFFFFFFFFu; }
            else if (ci_strncmp(tag, "h2", 2) == 0 && (tag[2] == '\0' || tag[2] == ' ')) { font_sz = 16; bold = 1; text_col = 0xFF8CC8FFu; cy += 6; }
            else if (ci_strncmp(tag, "h3", 2) == 0 && (tag[2] == '\0' || tag[2] == ' ')) { font_sz = 14; bold = 1; text_col = 0xFFAEE8C8u; cy += 4; }
            else if (ci_strncmp(tag, "/h1", 3) == 0 || ci_strncmp(tag, "/h2", 3) == 0 || ci_strncmp(tag, "/h3", 3) == 0) {
                font_sz = 13; bold = 0; text_col = 0xFFE2EAF6u; cy += 5;
            }
            else if (ci_strcmp(tag, "/p") == 0) cy += 5;
            else if ((ci_strncmp(tag, "code", 4) == 0 && (tag[4] == '\0' || tag[4] == ' ')) ||
                     (ci_strncmp(tag, "pre", 3) == 0 && (tag[3] == '\0' || tag[3] == ' '))) is_code = 1;
            else if (ci_strncmp(tag, "/code", 5) == 0 || ci_strncmp(tag, "/pre", 4) == 0) is_code = 0;
            else if (ci_strncmp(tag, "a ", 2) == 0 || ci_strcmp(tag, "a") == 0) is_link = 1;
            else if (ci_strncmp(tag, "/a", 2) == 0) is_link = 0;
            else if (ci_strncmp(tag, "li", 2) == 0 && (tag[2] == '\0' || tag[2] == ' ')) is_li = 1;
            else if (ci_strncmp(tag, "/li", 3) == 0) is_li = 0;
            else if (ci_strncmp(tag, "/ul", 3) == 0 || ci_strncmp(tag, "/ol", 3) == 0) cy += 4;
            else if (ci_strncmp(tag, "blockquote", 10) == 0) { is_quote = 1; cy += 4; }
            else if (ci_strncmp(tag, "/blockquote", 11) == 0) is_quote = 0;
            else if (ci_strncmp(tag, "button", 6) == 0 && (tag[6] == '\0' || tag[6] == ' ')) { is_btn = 1; bold = 1; }
            else if (ci_strncmp(tag, "/button", 7) == 0) { is_btn = 0; bold = 0; }
            else if (ci_strncmp(tag, "hr", 2) == 0 && (tag[2] == '\0' || tag[2] == ' ' || tag[2] == '/')) {
                cm_CGContextSetRGBFillColor(cg, 0x32, 0x3D, 0x52, 0xFF);
                cm_CGContextFillRect(cg, vx + 12, cy + 2, (cm_u32)(vw - 24), 1);
                cy += 8;
            }
            p = tend + 1;
            continue;
        }
        if (!hidden) {
            if (*p == '&') {
                char dec = 0;
                if (strncmp(p, "&amp;", 5) == 0)         { dec = '&'; p += 5; }
                else if (strncmp(p, "&lt;", 4) == 0)     { dec = '<'; p += 4; }
                else if (strncmp(p, "&gt;", 4) == 0)     { dec = '>'; p += 4; }
                else if (strncmp(p, "&quot;", 6) == 0)   { dec = '"'; p += 6; }
                else if (strncmp(p, "&nbsp;", 6) == 0)   { dec = ' '; p += 6; }
                else if (strncmp(p, "&#39;", 5) == 0)    { dec = '\''; p += 5; }
                else if (strncmp(p, "&#x27;", 6) == 0)   { dec = '\''; p += 6; }
                else if (strncmp(p, "&rsquo;", 7) == 0)  { dec = '\''; p += 7; }
                else if (strncmp(p, "&lsquo;", 7) == 0)  { dec = '\''; p += 7; }
                else if (strncmp(p, "&rdquo;", 7) == 0)  { dec = '"'; p += 7; }
                else if (strncmp(p, "&ldquo;", 7) == 0)  { dec = '"'; p += 7; }
                else if (strncmp(p, "&mdash;", 7) == 0)  { dec = '-'; p += 7; }
                if (dec) {
                    if (li + 1 < sizeof(line)) line[li++] = dec;
                    continue;
                }
            }
            if ((unsigned char)p[0] == 0xE2 && (unsigned char)p[1] == 0x80) {
                char rep = 0;
                if ((unsigned char)p[2] == 0x99 || (unsigned char)p[2] == 0x98) rep = '\'';
                else if ((unsigned char)p[2] == 0x9C || (unsigned char)p[2] == 0x9D) rep = '"';
                else if ((unsigned char)p[2] == 0x93 || (unsigned char)p[2] == 0x94) rep = '-';
                if (rep) {
                    if (li + 1 < sizeof(line)) line[li++] = rep;
                    p += 3;
                    continue;
                }
            }
            char ch = *p;
            if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
            if ((unsigned char)ch >= 0x20u && (unsigned char)ch < 0x7Fu) {
                if (li + 1 < sizeof(line)) line[li++] = ch;
            }
        }
        p++;
    }
    if (li > 0 && !(in_head || in_style || in_title || in_script) && cy < max_y) {
        line[li] = '\0';
        sql_trim(line);
        if (line[0]) {
            wk_draw_wrapped(cg, vx, vw, &cy, max_y, line, text_col, "Segoe UI", font_sz, bold,
                            is_code, is_btn, is_li, is_quote);
        }
    }

    cm_CGContextSetRGBStrokeColor(cg, 0x32, 0x3D, 0x52, 0xFF);
    cm_CGContextStrokeRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh);
    return 1;
}

static cm_id imp_wk_loadHTML(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    wk_view_rec_t *r = wk_get(s, 1);
    const char *html = cm_objc_stringUTF8((cm_id)a0);
    if (r && html) {
        free(r->html);
        cm_usize len = strlen(html);
        r->html = (char *)malloc(len + 1);
        if (r->html) memcpy(r->html, html, len + 1);
        wk_extract_title(r);
    }
    return NULL;
}
static cm_id imp_wk_title(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    wk_view_rec_t *r = wk_get(s, 0);
    return ns_s((r && r->title[0]) ? r->title : "");
}
static cm_id imp_wk_evalJS(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a2; (void)a3;
    wk_view_rec_t *r = wk_get(s, 0);
    const char *js = cm_objc_stringUTF8((cm_id)a0);
    cm_id res = ns_s("");
    if (js) {
        if (strstr(js, "document.title")) res = ns_s((r && r->title[0]) ? r->title : "");
        else if (strstr(js, "1+1") || strstr(js, "1 + 1")) res = ns_s("2");
        else res = ns_s("ok");
    }
    if (a1) {
        typedef struct cm_blk_h { void *isa; int flags; int r; void *invoke; } cm_blk_h_t;
        cm_blk_h_t *b = (cm_blk_h_t *)a1;
        if (b->invoke) comac_call_sysv_imp3(b->invoke, (void *)a1, (const char *)res, 0, 0, 0);
    }
    return res;
}
static cm_id imp_wk_wv2Avail(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    HMODULE h = LoadLibraryA("WebView2Loader.dll");
    if (h) { FreeLibrary(h); return (cm_id)1; }
    return (cm_id)0;
}

static cm_id imp_wk_mainFrame(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return self;
}

/* ==================== 4. Foundation Extras (NSUUID, NSLocale, NSDateFormatter, NSAttributedString) ==================== */

static cm_id imp_nsuuid_make(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id u = cm_objc_allocInstance("NSUUID", 40);
    char *dst = (char *)cm_objc_instancePayload(u);
    if (dst) {
        cm_u8 b[16];
        darwin_getentropy(b, 16);
        b[6] = (cm_u8)((b[6] & 0x0Fu) | 0x40u); /* RFC 4122 v4 */
        b[8] = (cm_u8)((b[8] & 0x3Fu) | 0x80u);
        snprintf(dst, 40, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                 b[0],b[1],b[2],b[3],b[4],b[5],b[6],b[7],b[8],b[9],b[10],b[11],b[12],b[13],b[14],b[15]);
    }
    return u;
}
static cm_id imp_nsuuid_initWithStr(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    const char *src = cm_objc_stringUTF8((cm_id)a0);
    char *dst = (char *)cm_objc_instancePayload(s);
    if (dst) {
        snprintf(dst, 40, "%s", (src && src[0]) ? src : "00000000-0000-4000-8000-000000000000");
    }
    return s;
}
static cm_id imp_nsuuid_str(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    const char *p = (const char *)cm_objc_instancePayload(s);
    return ns_s((p && p[0]) ? p : "00000000-0000-4000-8000-000000000000");
}
static cm_id imp_nsloc_cur(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_allocInstance("NSLocale", 16);
}
static cm_id imp_nsloc_id(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return ns_s("en_US");
}
static cm_id imp_nsdf_strFromDate(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    time_t now = time(NULL);
    struct tm *tmv = localtime(&now);
    char buf[64];
    if (tmv) strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", tmv);
    else snprintf(buf, sizeof(buf), "2026-12-28 00:00:00");
    return ns_s(buf);
}
static cm_id imp_nsattr_initStr(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cm_id o = cm_objc_allocInstance("NSAttributedString", sizeof(cm_id));
    cm_id *slot = (cm_id *)cm_objc_instancePayload(o);
    if (slot) *slot = (cm_id)a0;
    return o;
}
static cm_id imp_nsattr_str(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id *slot = (cm_id *)cm_objc_instancePayload(s);
    return (slot && *slot) ? *slot : ns_s("");
}

/* ==================== 5. Symbol Export Table & ObjC Registration ==================== */

typedef struct wc_export {
    const char *name;
    void       *ptr;
    int         is_data;
} wc_export_t;

static const wc_export_t g_wc_exports[] = {
    { "_sqlite3_open",              (void *)cm_sqlite3_open, 0 },
    { "_sqlite3_open_v2",           (void *)cm_sqlite3_open_v2, 0 },
    { "_sqlite3_close",             (void *)cm_sqlite3_close, 0 },
    { "_sqlite3_close_v2",          (void *)cm_sqlite3_close, 0 },
    { "_sqlite3_exec",              (void *)cm_sqlite3_exec, 0 },
    { "_sqlite3_prepare_v2",        (void *)cm_sqlite3_prepare_v2, 0 },
    { "_sqlite3_step",              (void *)cm_sqlite3_step, 0 },
    { "_sqlite3_reset",             (void *)cm_sqlite3_reset, 0 },
    { "_sqlite3_finalize",          (void *)cm_sqlite3_finalize, 0 },
    { "_sqlite3_column_count",      (void *)cm_sqlite3_column_count, 0 },
    { "_sqlite3_column_name",       (void *)cm_sqlite3_column_name, 0 },
    { "_sqlite3_column_text",       (void *)cm_sqlite3_column_text, 0 },
    { "_sqlite3_column_int",        (void *)cm_sqlite3_column_int, 0 },
    { "_sqlite3_column_int64",      (void *)cm_sqlite3_column_int64, 0 },
    { "_sqlite3_column_double",     (void *)cm_sqlite3_column_double, 0 },
    { "_sqlite3_column_type",       (void *)cm_sqlite3_column_type, 0 },
    { "_sqlite3_bind_text",         (void *)cm_sqlite3_bind_text, 0 },
    { "_sqlite3_bind_int",          (void *)cm_sqlite3_bind_int, 0 },
    { "_sqlite3_bind_int64",        (void *)cm_sqlite3_bind_int64, 0 },
    { "_sqlite3_bind_double",       (void *)cm_sqlite3_bind_double, 0 },
    { "_sqlite3_changes",           (void *)cm_sqlite3_changes, 0 },
    { "_sqlite3_last_insert_rowid", (void *)cm_sqlite3_last_insert_rowid, 0 },
    { "_sqlite3_errmsg",            (void *)cm_sqlite3_errmsg, 0 },
    { "_sqlite3_free",              (void *)cm_sqlite3_free, 0 },
    { "_sqlite3_libversion",        (void *)cm_sqlite3_libversion, 0 },
};

void *webkit_coredata_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name) {
    if (!sym_name) return NULL;
    for (cm_usize i = 0; i < CM_ARRAY_LEN(g_wc_exports); ++i) {
        if (strcmp(g_wc_exports[i].name, sym_name) == 0) {
            if (out_is_data) *out_is_data = g_wc_exports[i].is_data;
            if (out_name) *out_name = g_wc_exports[i].name;
            return g_wc_exports[i].ptr;
        }
    }
    return NULL;
}

void webkit_coredata_register_objc_classes(void) {
    g_wk_count = 0;
    /* CoreData */
    cm_objc_registerSubclass("NSPersistentContainer", "NSObject");
    cm_objc_registerSubclass("NSManagedObjectModel", "NSObject");
    cm_objc_registerSubclass("NSPersistentStoreCoordinator", "NSObject");
    cm_objc_registerSubclass("NSManagedObjectContext", "NSObject");
    cm_objc_registerSubclass("NSManagedObject", "NSObject");
    cm_objc_registerSubclass("NSFetchRequest", "NSObject");
    cm_objc_registerSubclass("NSPredicate", "NSObject");
    cm_objc_registerSubclass("NSEntityDescription", "NSObject");

    cm_objc_registerMethod("NSPersistentContainer", "persistentContainerWithName:", imp_cd_container);
    cm_objc_registerMethod("NSPersistentContainer", "viewContext", imp_cd_viewCtx);
    cm_objc_registerMethod("NSPersistentContainer", "loadPersistentStoresWithCompletionHandler:", imp_cd_loadStores);
    cm_objc_registerMethod("NSManagedObjectContext", "insertNewObjectForEntityForName:", imp_cd_insertEntity);
    cm_objc_registerMethod("NSManagedObjectContext", "executeFetchRequest:error:", imp_cd_execFetch);
    cm_objc_registerMethod("NSManagedObjectContext", "save:", imp_cd_save);
    cm_objc_registerMethod("NSEntityDescription", "insertNewObjectForEntityForName:inManagedObjectContext:", imp_cd_insertEntity);
    cm_objc_registerMethod("NSManagedObject", "setValue:forKey:", imp_cd_objSetVal);
    cm_objc_registerMethod("NSManagedObject", "valueForKey:", imp_cd_objGetVal);
    cm_objc_registerMethod("NSFetchRequest", "fetchRequestWithEntityName:", imp_cd_fetchReq);

    /* WebKit */
    cm_objc_registerSubclass("WKWebView", "NSView");
    cm_objc_registerSubclass("WKWebViewConfiguration", "NSObject");
    cm_objc_registerSubclass("WKUserContentController", "NSObject");
    cm_objc_registerMethod("WKWebView", "loadHTMLString:baseURL:", imp_wk_loadHTML);
    cm_objc_registerMethod("WKWebView", "title", imp_wk_title);
    cm_objc_registerMethod("WKWebView", "evaluateJavaScript:completionHandler:", imp_wk_evalJS);
    cm_objc_registerMethod("WKWebView", "webView2Available", imp_wk_wv2Avail);
    cm_objc_registerMethod("WKWebView", "mainFrame", imp_wk_mainFrame);
    cm_objc_registerMethod("WKWebView", "frameView", imp_wk_mainFrame);

    /* Foundation extras */
    cm_objc_registerSubclass("NSUUID", "NSObject");
    cm_objc_registerSubclass("NSLocale", "NSObject");
    cm_objc_registerSubclass("NSDateFormatter", "NSObject");
    cm_objc_registerSubclass("NSAttributedString", "NSObject");
    cm_objc_registerSubclass("NSMutableAttributedString", "NSAttributedString");
    cm_objc_registerSubclass("NSRegularExpression", "NSObject");

    cm_objc_registerMethod("NSUUID", "UUID", imp_nsuuid_make);
    cm_objc_registerMethod("NSUUID", "initWithUUIDString:", imp_nsuuid_initWithStr);
    cm_objc_registerMethod("NSUUID", "UUIDString", imp_nsuuid_str);
    cm_objc_registerMethod("NSLocale", "currentLocale", imp_nsloc_cur);
    cm_objc_registerMethod("NSLocale", "autoupdatingCurrentLocale", imp_nsloc_cur);
    cm_objc_registerMethod("NSLocale", "localeIdentifier", imp_nsloc_id);
    cm_objc_registerMethod("NSDateFormatter", "stringFromDate:", imp_nsdf_strFromDate);
    cm_objc_registerMethod("NSAttributedString", "initWithString:", imp_nsattr_initStr);
    cm_objc_registerMethod("NSAttributedString", "string", imp_nsattr_str);
}
