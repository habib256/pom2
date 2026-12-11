// A2FileCmd XL 1.0, docview.c. Host layout core; see NOTICE.TXT.
struct Layout { unsigned char lm, rm, mi, ma, inv, centre, nd, td, pg, brk; };
struct Start { unsigned int off, skip; struct Layout lay; };
struct Start host_starts[16];
char host_rb[81];
unsigned char host_ra[81];
unsigned char host_vbuf[112];
Services a;
struct State {
    struct Start next;
    struct Layout lay, line_lay;
    void* vf_;
    unsigned int vlen_, vpos_;
    unsigned int vbase_;
    unsigned int line_off_;
    unsigned char papyrus_;
    unsigned char raw_;
    unsigned char row_, rc_, left_;
    unsigned char endmark_;
    unsigned int skip_rows_, rows_done_;
    unsigned char done_;
    unsigned char page_, known_, head_;
    unsigned int first_;
};
struct State host_state;
inline static constexpr const char iso[] = "{e}e|u\\c@a[o";
inline static constexpr const char vowels[] = "aeiou";
int getc_(void)
{
    if(!a.budget--) throw DocumentLimit{};
    if (host_state.vpos_ >= host_state.vlen_) {
        host_state.vbase_ += host_state.vlen_;
        host_state.vpos_ = 0;
        host_state.vlen_ = a.fread(host_vbuf, 1, 112, host_state.vf_);
        if (host_state.vbase_ + host_state.vlen_ < host_state.vbase_) {
            host_state.vlen_ = 0xFFFF - host_state.vbase_;
            if (!host_state.vlen_) host_state.done_ = 2;
        }
        if (!host_state.vlen_) {
            return -1;
        }
    }
    return host_vbuf[host_state.vpos_++];
}
unsigned int tell_(void) { return host_state.vbase_ + host_state.vpos_; }
void seek_(unsigned int off)
{
    if (off >= host_state.vbase_ && off < host_state.vbase_ + host_state.vlen_) { host_state.vpos_ = off - host_state.vbase_; return; }
    if (a.fseek(host_state.vf_, (long)off, SEEK_SET)) host_state.done_ = 2;
    host_state.vbase_ = off;
    host_state.vlen_ = host_state.vpos_ = 0;
}
int rd(void)
{
    int c = getc_();
    if (host_state.papyrus_ && c >= 0 && c != 0xFF) c &= 0x7F;
    return c;
}
void pad(void)
{
    host_state.left_ = host_state.lay.lm + host_state.lay.mi;
    if (host_state.left_ > 79 - 10) host_state.left_ = 79 - 10;
    a.memset(host_rb, ' ', host_state.left_);
    a.memset(host_ra, 0, host_state.left_);
    host_state.rc_ = host_state.left_;
}
void emit(void)
{
    unsigned char i, x, now = 0;
    ++host_state.rows_done_;
    if (host_state.skip_rows_) --host_state.skip_rows_;
    else if (host_state.row_ <= 21) {
        i = 0;
        x = 0;
        if (host_state.lay.centre || host_state.line_lay.centre) {
            i = x = host_state.left_;
            if (host_state.lay.rm > host_state.rc_) x += (unsigned char)(host_state.lay.rm - host_state.rc_) >> 1;
        }
        a.gotoxy(x, host_state.row_);
        for (; i < host_state.rc_; ++i) {
            if (host_ra[i] != now) { now = host_ra[i]; a.revers(now); }
            a.cputc(host_rb[i]);
        }
        if (now) a.revers(0);
        if (++host_state.row_ > 21) { host_state.next.off = host_state.line_off_; host_state.next.skip = host_state.rows_done_; host_state.next.lay = host_state.line_lay; }
    }
    pad();
}
void put_(unsigned char c)
{
    unsigned char i, rm = host_state.lay.rm;
    if (rm > 79) rm = 79;
    if (rm < host_state.left_ + 10) rm = host_state.left_ + 10;
    if (host_state.rc_ >= rm) {
        if (c == ' ') { emit(); return; }
        for (i = rm - 1; i > host_state.left_ && host_rb[i] != ' '; --i) ;
        if (i > host_state.left_ && (unsigned char)(host_state.lay.lm + host_state.lay.mi) <= i + 1) {
            rm -= i + 1;
            host_state.rc_ = i;
            emit();
            a.memcpy(host_rb + host_state.rc_, host_rb + i + 1, rm);
            a.memcpy(host_ra + host_state.rc_, host_ra + i + 1, rm);
            host_state.rc_ += rm;
        } else emit();
    }
    host_rb[host_state.rc_] = c;
    host_ra[host_state.rc_] = host_state.lay.inv;
    ++host_state.rc_;
}
unsigned char plain(unsigned char c)
{
    unsigned char i;
    if (!host_state.raw_)
        for (i = 0; i < sizeof iso - 1; i += 2)
            if (c == (unsigned char)iso[i]) return iso[i + 1];
    return c;
}
void rule(void)
{
    unsigned char i = host_state.lay.rm > 79 ? 79 : host_state.lay.rm;
    while (host_state.rc_ < i) { host_rb[host_state.rc_] = '-'; host_ra[host_state.rc_] = 0; ++host_state.rc_; }
    emit();
}
inline static constexpr const char cmds[] = "MGMDMIMACEPCCLJDTDIGIDSGISSPNDDBEN";
unsigned char epistole(void)
{
    int c;
    unsigned char k1, k2 = 0, i;
    unsigned int n = 0;
    c = rd();
    if (c == '_') {
    ends:
        for (n = 0; n < 2 && (c = rd()) >= 'A' && c <= 'Z'; ++n) ;
        if (n < 2 && c >= 0) (--host_state.vpos_);
        host_state.endmark_ = 1;
        return 1;
    }
    if (c < 'A' || c > 'z') { if (c >= 0) (--host_state.vpos_); return 0; }
    k1 = c & 0xDF;
    c = rd();
    if (c >= 'A' && c <= 'z') k2 = c & 0xDF; else if (c >= 0) (--host_state.vpos_);
    while ((c = rd()) >= '0' && c <= '9') n = n * 10 + (c - '0');
    if (c >= 0) (--host_state.vpos_);
    if (n > 79) n = 79;
    if (host_state.rc_ == host_state.left_ && rd() != ' ') (--host_state.vpos_);
    for (i = 0; i < sizeof cmds - 1 && (cmds[i] != k1 || cmds[i + 1] != k2); i += 2) ;
    switch (i >> 1) {
    case 0: host_state.lay.lm = n; goto margin;
    case 1: host_state.lay.rm = n ? n : 79; goto margin;
    case 2: host_state.lay.mi = n;
    case 3: host_state.lay.ma = n;
    margin: if (host_state.rc_ == host_state.left_) pad(); break;
    case 4: host_state.lay.centre = 1; break;
    case 5: case 6: case 7: host_state.lay.centre = 0; break;
    case 8: host_state.lay.td = n; break;
    case 9: case 10: host_state.lay.inv = 1; break;
    case 11: case 12: host_state.lay.inv = 0; break;
    case 13: host_state.lay.brk = 1; break;
    case 14: host_state.lay.nd = n > 8 ? 8 : n; break;
    case 15: case 16:
        for (;;) {
            while ((c = rd()) != '_') if (c < 0) return 1;
            if (rd() == '_') goto ends;
        }
    }
    return 1;
}
unsigned char calc_vars[12 * 12];
unsigned char* fp_zsave;
unsigned char calc_eval(const char* p) { (void)p; return 0; }
void calc_assign(const char* p) { (void)p; }
void calc_forget(const char* p) { (void)p; }
const char* calc_format(unsigned char nd) { (void)nd; return ""; }
typedef char copy_buf_fits[512 + 1 - 12 * 12 - 64 - 0xB0];
unsigned int scan_off;
void gather(void)
{
    int c;
    unsigned char n = 0;
    while ((c = rd()) >= 32 && c != ']')
        if (c != ' ' && n < 64 - 1) { ((char*)a.copy_buf + 12 * 12)[n] = c; ++n; }
    if (c >= 0 && c < 32) (--host_state.vpos_);
    ((char*)a.copy_buf + 12 * 12)[n] = 0;
}
void calc_field(char kind)
{
    const char* p = ((char*)a.copy_buf + 12 * 12);
    unsigned char n;
    gather();
    if (kind == '*') { calc_forget(((char*)a.copy_buf + 12 * 12)); return; }
    if (*p != '?') { calc_assign(((char*)a.copy_buf + 12 * 12)); return; }
    if (calc_eval(++p)) {
        p = calc_format(host_state.lay.nd);
        for (n = 0; p[n] && p[n] != ','; ++n) ;
        if (host_state.lay.td > n)
            for (n = host_state.left_ + host_state.lay.td - 1 - n; host_state.rc_ < n; ) {
                put_(' ');
                if (host_state.rc_ == host_state.left_) break;
            }
        for (; *p; ++p) put_(*p);
        return;
    }
    host_state.lay.inv |= 2;
    for (; *p; ++p) put_(plain((unsigned char)*p));
    host_state.lay.inv &= 1;
}
void calc_to(unsigned int off)
{
    int c;
    if (off < scan_off) { a.memset((a.copy_buf), 0, 12 * 12); scan_off = 0; }
    a.memcpy(calc_vars, (a.copy_buf), 12 * 12);
    seek_(scan_off);
    while (tell_() < off && (c = rd()) >= 0) {
        if (c == '_') { epistole(); continue; }
        if (c != '#') continue;
        c = rd();
        if (c == ':' || c == '*') {
            gather();
            if (c == '*') calc_forget(((char*)a.copy_buf + 12 * 12));
            else if (((char*)a.copy_buf + 12 * 12)[0] != '?') calc_assign(((char*)a.copy_buf + 12 * 12));
        } else if (c >= 0) (--host_state.vpos_);
    }
    scan_off = off;
    a.memcpy((a.copy_buf), calc_vars, 12 * 12);
}
void code(void)
{
    int c = rd();
    unsigned char n = 0;
    if (c == 6) host_state.lay.centre = 2;
    if (c == 5) host_state.lay.brk = 1;
    while (c >= 0 && c != 0xFF && ++n < 16) c = rd();
}
void show_def(unsigned int kk)
{
    static struct Layout keep;
    unsigned int back = tell_();
    unsigned char c, n, h;
    keep = host_state.lay;
    seek_(0);
    while (tell_() < back && (c = rd()) != 0xFF)
        if (c == '_' && (unsigned char)(rd() & 0xDF) == (unsigned char)kk
            && (unsigned char)(rd() & 0xDF) == (unsigned char)(kk >> 8)) {
            for (host_state.endmark_ = 0; !host_state.endmark_ && host_state.row_ <= 21; ) {
                pad();
                while ((c = rd()) != 13 && c != 0xFF && !host_state.endmark_) {
                    if (c == '_' && epistole()) continue;
                    if (c == '%') {
                        c = rd();
                        if (c != '$') {
                            if (c != 0xFF) (--host_state.vpos_);
                            c = '%';
                        } else {
                            n = host_state.lay.pg;
                            h = 100;
                            do {
                                for (c = '0'; n >= h; n -= h) ++c;
                                if (host_state.lay.pg >= h) put_(c);
                                h -= 90;
                            } while (h == 10);
                            c = n | '0';
                        }
                    }
                    put_(plain(c));
                }
                if (c == 0xFF) break;
                if (!host_state.endmark_ || host_state.rc_ > host_state.left_) emit();
            }
            break;
        }
    host_state.lay = keep;
    pad();
    seek_(back);
}
unsigned char render_line(void)
{
    int c, c2;
    unsigned char first = 1, n;
    host_state.line_off_ = tell_();
    host_state.line_lay = host_state.lay;
    host_state.rows_done_ = 0;
    pad();
    for (;;) {
        c = rd();
        if (c <= 0) {
            if (first) return 0;
            if (!c) (--host_state.vpos_);
            break;
        }
        first = 0;
        if (c == 13) { c2 = rd(); if (c2 != 10 && c2 >= 0) (--host_state.vpos_); break; }
        if (c == 10) break;
        if (host_state.row_ > 21) return 1;
        if (host_state.lay.brk) {
            if (host_state.rc_ > host_state.left_) emit();
            show_def(('D' | 'B' << 8));
            rule();
            host_state.lay.brk = 0;
            if (host_state.lay.pg != 255) ++host_state.lay.pg;
            show_def(('E' | 'N' << 8));
            if (host_state.row_ > 21) return 1;
        }
        if (host_state.papyrus_) {
            if (c == 0xFF) { code(); continue; }
            if (c >= 0x18 && c <= 0x1C) { put_(host_state.raw_ ? '?' : vowels[c - 0x18]); continue; }
            if (c == 3) { host_state.lay.centre = 2; continue; }
        } else {
            if (c == '_' && epistole()) continue;
            if (c == '#') {
                c2 = rd();
                if (c2 == ':' || c2 == '*') { calc_field(c2); continue; }
                if (c2 >= 'A') {
                    (--host_state.vpos_);
                    host_state.lay.inv |= 2;
                    continue;
                }
                if (c2 >= 0) (--host_state.vpos_);
            }
            if (host_state.lay.inv & 2) {
                if (c == ']') { host_state.lay.inv &= 1; continue; }
            }
            if (c == '^' && !host_state.raw_ && host_state.rc_ > host_state.left_) continue;
            if (c >= 0x80) {
                n = host_state.lay.inv;
                host_state.lay.inv |= 1;
                put_(plain((unsigned char)c & 0x7F));
                host_state.lay.inv = n;
                continue;
            }
        }
        if (c == 9) { do put_(' '); while ((host_state.rc_ & 3) && host_state.rc_ < 79); continue; }
        if (c < 32 || c == 127) continue;
        put_(plain((unsigned char)c));
    }
    if (host_state.rc_ > host_state.left_ || host_state.rows_done_ == 0) {
        if (host_state.row_ > 21) return 1;
        emit();
    }
    if (host_state.lay.centre == 2) host_state.lay.centre = 0;
    host_state.lay.inv &= 1;
    host_state.lay.mi = host_state.lay.ma;
    host_state.next.off = tell_(); host_state.next.skip = 0; host_state.next.lay = host_state.lay;
    return 1;
}
void render_page(const struct Start* st)
{
    host_state.done_ = 0;
    if (!host_state.papyrus_) calc_to(st->off);
    seek_(st->off);
    host_state.skip_rows_ = st->skip;
    host_state.lay = st->lay;
    host_state.row_ = 1;
    while (host_state.row_ <= 21)
        if (!render_line()) {
            host_state.done_ |= 1;
            show_def(('D' | 'B' << 8));
            if (host_state.row_ > 21) host_state.done_ &= 2;
            return;
        }
    seek_(host_state.next.off);
    if (rd() <= 0) host_state.done_ |= 1;
}
void sniff(void)
{
    unsigned int i, n = 0;
    seek_(0);
    getc_();
    for (i = 0; i < host_state.vlen_; ++i) if (host_vbuf[i] & 0x80) ++n;
    host_state.papyrus_ = n > host_state.vlen_ / 2;
    seek_(0);
}
void first_page(void)
{
    host_starts->off = 0; host_starts->skip = 0;
    a.memset(&host_starts->lay, 0, sizeof host_starts->lay);
    host_starts->lay.rm = 79;
    host_starts->lay.nd = 2;
    host_starts->lay.pg = 1;
    a.memset((a.copy_buf), 0, 12 * 12);
    scan_off = 0;
}
struct Start* slot(void)
{
    return host_starts + ((host_state.head_ + host_state.page_) & (16 - 1));
}
