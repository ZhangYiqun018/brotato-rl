/* Native C++ (-O3 -march=native) MinGRU policy inference sidecar for retail
 * Brotato headless evaluation.
 *
 * Implements the EXACT same float32 forward pass as brotato_policy.gd and
 * src/algo.cu (linear encoder -> L layers of MinGRU -> linear decoder), over a
 * minimal binary TCP protocol so Godot 3.x (StreamPeerTCP) runs inference in
 * ~0.08 ms instead of ~50 ms of interpreted GDScript loops.
 *
 * Wire protocol (little-endian):
 *   Client -> Server:
 *     cmd = 0 (1 byte)                      : reset MinGRU hidden state
 *     cmd = 1 (1 byte) + float32[obs_size]  : forward step
 *   Server -> Client:
 *     cmd 0 reply: uint8_t(1)
 *     cmd 1 reply: float32[actions + 1]     (actions logits + value)
 */
#include <arpa/inet.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>
#include "brotato_enc_cpu.h"

static std::vector<uint8_t> b64_decode(const std::string& in) {
    static const int8_t T[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::vector<uint8_t> out;
    out.reserve((in.size() * 3) / 4);
    int val = 0, valb = -8;
    for (unsigned char c : in) {
        int8_t d = T[c];
        if (d == -1) continue;
        val = (val << 6) + d;
        valb += 6;
        if (valb >= 0) {
            out.push_back((uint8_t)((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

static bool extract_int(const std::string& s, size_t start, const char* key, int& out) {
    std::string needle = std::string("\"") + key + "\"";
    size_t pos = s.find(needle, start);
    if (pos == std::string::npos) return false;
    pos = s.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    pos++;
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n')) pos++;
    out = std::atoi(s.c_str() + pos);
    return true;
}

static bool extract_tensor(const std::string& s, const char* name, std::vector<float>& dst, size_t expected_floats) {
    std::string needle = std::string("\"name\":\"") + name + "\"";
    size_t pos = s.find(needle);
    if (pos == std::string::npos) {
        needle = std::string("\"name\": \"") + name + "\"";
        pos = s.find(needle);
    }
    if (pos == std::string::npos) return false;
    size_t dpos = s.find("\"data\"", pos);
    if (dpos == std::string::npos) return false;
    size_t q1 = s.find('"', s.find(':', dpos) + 1);
    if (q1 == std::string::npos) return false;
    size_t q2 = s.find('"', q1 + 1);
    if (q2 == std::string::npos) return false;
    std::vector<uint8_t> raw = b64_decode(s.substr(q1 + 1, q2 - q1 - 1));
    if (raw.size() != expected_floats * sizeof(float)) return false;
    dst.resize(expected_floats);
    std::memcpy(dst.data(), raw.data(), raw.size());
    return true;
}

static bool extract_int_scoped(const std::string& s, size_t start, size_t end, const char* key, int& out) {
    std::string needle = std::string("\"") + key + "\"";
    size_t pos = s.find(needle, start);
    if (pos == std::string::npos || pos >= end) return false;
    pos = s.find(':', pos + needle.size());
    if (pos == std::string::npos || pos >= end) return false;
    pos++;
    while (pos < end && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n')) pos++;
    out = std::atoi(s.c_str() + pos);
    return true;
}

static bool extract_string(const std::string& s, size_t start, const char* key, std::string& out) {
    std::string needle = std::string("\"") + key + "\"";
    size_t pos = s.find(needle, start);
    if (pos == std::string::npos) return false;
    size_t brace = s.find('}', start);
    if (brace != std::string::npos && pos > brace) return false;
    pos = s.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    size_t q1 = s.find('"', pos + 1);
    if (q1 == std::string::npos) return false;
    size_t q2 = s.find('"', q1 + 1);
    if (q2 == std::string::npos) return false;
    out = s.substr(q1 + 1, q2 - q1 - 1);
    return true;
}

static bool extract_brotato_enc_spec(const std::string& s, size_t layout_pos, BtEncSpec& spec) {
    size_t epos = s.find("\"encoder\"", layout_pos);
    if (epos == std::string::npos) return false;
    size_t open = s.find('{', epos);
    if (open == std::string::npos) return false;
    size_t close = s.find('}', open);
    if (close == std::string::npos) return false;
    std::memset(&spec, 0, sizeof(spec));
    bool ok =
        extract_int_scoped(s, open, close, "obs_size", spec.obs_size) &&
        extract_int_scoped(s, open, close, "emb_dim", spec.emb_dim) &&
        extract_int_scoped(s, open, close, "char_rows", spec.char_rows) &&
        extract_int_scoped(s, open, close, "wpn_rows", spec.wpn_rows) &&
        extract_int_scoped(s, open, close, "item_rows", spec.item_rows) &&
        extract_int_scoped(s, open, close, "enemy_rows", spec.enemy_rows) &&
        extract_int_scoped(s, open, close, "wpn_base", spec.wpn_base) &&
        extract_int_scoped(s, open, close, "wpn_stride", spec.wpn_stride) &&
        extract_int_scoped(s, open, close, "weapon_slots", spec.weapon_slots) &&
        extract_int_scoped(s, open, close, "shop_base", spec.shop_base) &&
        extract_int_scoped(s, open, close, "shop_stride", spec.shop_stride) &&
        extract_int_scoped(s, open, close, "shop_slots", spec.shop_slots) &&
        extract_int_scoped(s, open, close, "char_idx", spec.char_idx) &&
        extract_int_scoped(s, open, close, "crate_kind", spec.crate_kind) &&
        extract_int_scoped(s, open, close, "crate_id", spec.crate_id) &&
        extract_int_scoped(s, open, close, "hi_base", spec.hi_base) &&
        extract_int_scoped(s, open, close, "hi_count", spec.hi_count) &&
        extract_int_scoped(s, open, close, "hi_wpn_base", spec.hi_wpn_base) &&
        extract_int_scoped(s, open, close, "hi_shop_base", spec.hi_shop_base) &&
        extract_int_scoped(s, open, close, "hi_crate_idx", spec.hi_crate_idx) &&
        extract_int_scoped(s, open, close, "enkind_base", spec.enkind_base) &&
        extract_int_scoped(s, open, close, "enkind_count", spec.enkind_count) &&
        extract_int_scoped(s, open, close, "id_hi_shift", spec.id_hi_shift) &&
        extract_int_scoped(s, open, close, "shop_item_kind", spec.shop_item_kind) &&
        extract_int_scoped(s, open, close, "shop_weapon_kind", spec.shop_weapon_kind) &&
        extract_int_scoped(s, open, close, "ncat_slots", spec.ncat_slots) &&
        extract_int_scoped(s, open, close, "nraw_id_cols", spec.nraw_id_cols) &&
        extract_int_scoped(s, open, close, "cont_dim", spec.cont_dim) &&
        extract_int_scoped(s, open, close, "emb_total", spec.emb_total) &&
        extract_int_scoped(s, open, close, "packed_raw", spec.packed_raw) &&
        extract_int_scoped(s, open, close, "packed_dim", spec.packed_dim);
    return ok && bt_enc_spec_valid(&spec);
}

static inline float sigmoid_f(float x) {
    return 1.0f / (1.0f + std::exp(-x));
}

struct Policy {
    int obs_size = 0;
    int hidden = 0;
    int layers = 0;
    int actions = 0;
    bool use_brotato_emb = false;
    BtEncSpec enc_spec = {};
    std::vector<int> cont_map;
    std::vector<float> packed;
    std::vector<float> w_enc;                     /* [hidden, obs_size] or [hidden, packed_dim] */
    std::vector<float> char_emb;
    std::vector<float> wpn_emb;
    std::vector<float> item_emb;
    std::vector<float> enemy_emb;
    std::vector<float> w_dec;                     /* [actions + 1, hidden] */
    std::vector<std::vector<float>> w_mingru;     /* [layers][3*hidden, hidden] */
    std::vector<float> state;                     /* [layers * hidden] */
    std::vector<float> cur, nxt, comb;

    bool load(const std::string& path) {
        std::ifstream f(path, std::ios::binary);
        if (!f) return false;
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        size_t lpos = text.find("\"layout\"");
        if (lpos == std::string::npos) return false;
        if (!extract_int(text, lpos, "obs_size", obs_size)) return false;
        if (!extract_int(text, lpos, "hidden", hidden)) return false;
        if (!extract_int(text, lpos, "layers", layers)) return false;
        if (!extract_int(text, lpos, "actions", actions)) return false;

        std::string arch;
        extract_string(text, lpos, "arch", arch);
        use_brotato_emb = (arch == "brotato_emb");
        if (use_brotato_emb) {
            if (!extract_brotato_enc_spec(text, lpos, enc_spec)) return false;
            if (enc_spec.obs_size != obs_size) return false;
            cont_map.resize((size_t)enc_spec.cont_dim);
            if (!bt_enc_build_cont_map(&enc_spec, cont_map.data())) return false;
            packed.resize((size_t)enc_spec.packed_dim);
            if (!extract_tensor(text, "encoder.proj_w", w_enc, (size_t)hidden * enc_spec.packed_dim)) return false;
            if (!extract_tensor(text, "encoder.char_emb", char_emb, (size_t)enc_spec.char_rows * enc_spec.emb_dim)) return false;
            if (!extract_tensor(text, "encoder.wpn_emb", wpn_emb, (size_t)enc_spec.wpn_rows * enc_spec.emb_dim)) return false;
            if (!extract_tensor(text, "encoder.item_emb", item_emb, (size_t)enc_spec.item_rows * enc_spec.emb_dim)) return false;
            if (!extract_tensor(text, "encoder.enemy_emb", enemy_emb, (size_t)enc_spec.enemy_rows * enc_spec.emb_dim)) return false;
        } else {
            if (!extract_tensor(text, "encoder.weight", w_enc, (size_t)hidden * obs_size)) return false;
        }
        if (!extract_tensor(text, "decoder.weight", w_dec, (size_t)(actions + 1) * hidden)) return false;
        w_mingru.resize(layers);
        for (int l = 0; l < layers; l++) {
            char name[64];
            std::snprintf(name, sizeof(name), "mingru.%d.weight", l);
            if (!extract_tensor(text, name, w_mingru[l], (size_t)3 * hidden * hidden)) return false;
        }
        state.assign((size_t)layers * hidden, 0.0f);
        cur.resize(hidden);
        nxt.resize(hidden);
        comb.resize((size_t)3 * hidden);
        return true;
    }

    void reset() {
        std::fill(state.begin(), state.end(), 0.0f);
    }

    void step(const float* obs, float* out_logits_val) {
        /* 1. Encoder: brotato_emb pack + proj, or linear */
        const int H = hidden;
        const float* enc_in = obs;
        int in_dim = obs_size;
        if (use_brotato_emb) {
            bt_enc_pack_obs(&enc_spec, cont_map.data(), obs,
                            char_emb.data(), wpn_emb.data(), item_emb.data(), enemy_emb.data(),
                            packed.data());
            enc_in = packed.data();
            in_dim = enc_spec.packed_dim;
        }
        for (int r = 0; r < H; r++) {
            const float* row = &w_enc[(size_t)r * in_dim];
            float acc = 0.0f;
            for (int c = 0; c < in_dim; c++) acc += row[c] * enc_in[c];
            cur[r] = acc;
        }

        /* 2. L layers of MinGRU (exact match to src/algo.cu & brotato_policy.gd) */
        for (int l = 0; l < layers; l++) {
            const float* W = w_mingru[l].data();
            const int rows = 3 * H;
            for (int r = 0; r < rows; r++) {
                const float* row = &W[(size_t)r * H];
                float acc = 0.0f;
                for (int c = 0; c < H; c++) acc += row[c] * cur[c];
                comb[r] = acc;
            }
            float* st = &state[(size_t)l * H];
            for (int i = 0; i < H; i++) {
                float h_raw = comb[i];
                float g_raw = comb[H + i];
                float p_raw = comb[2 * H + i];
                float gate = sigmoid_f(g_raw);
                float h_tilde = (h_raw >= 0.0f) ? (h_raw + 0.5f) : sigmoid_f(h_raw);
                float h_new = (1.0f - gate) * st[i] + gate * h_tilde;
                float proj_sig = sigmoid_f(p_raw);
                st[i] = h_new;
                nxt[i] = proj_sig * h_new + (1.0f - proj_sig) * cur[i];
            }
            cur.swap(nxt);
        }

        /* 3. Linear decoder: out = cur @ w_dec^T (actions logits + value) */
        const int D = actions + 1;
        for (int r = 0; r < D; r++) {
            const float* row = &w_dec[(size_t)r * H];
            float acc = 0.0f;
            for (int c = 0; c < H; c++) acc += row[c] * cur[c];
            out_logits_val[r] = acc;
        }
    }
};

static bool recv_all(int fd, void* buf, size_t n) {
    uint8_t* p = (uint8_t*)buf;
    size_t got = 0;
    while (got < n) {
        ssize_t r = recv(fd, p + got, n - got, 0);
        if (r <= 0) return false;
        got += (size_t)r;
    }
    return true;
}

static bool send_all(int fd, const void* buf, size_t n) {
    const uint8_t* p = (const uint8_t*)buf;
    size_t sent = 0;
    while (sent < n) {
        ssize_t r = send(fd, p + sent, n - sent, MSG_NOSIGNAL);
        if (r <= 0) return false;
        sent += (size_t)r;
    }
    return true;
}

int main(int argc, char** argv) {
    std::string artifact;
    int port = 0;
    for (int i = 1; i < argc; i++) {
        if (std::strcmp(argv[i], "--artifact") == 0 && i + 1 < argc) artifact = argv[++i];
        else if (std::strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = std::atoi(argv[++i]);
    }
    if (artifact.empty()) {
        std::fprintf(stderr, "usage: %s --artifact policy.json [--port 0]\n", argv[0]);
        return 1;
    }

    Policy pol;
    if (!pol.load(artifact)) {
        std::fprintf(stderr, "policy_server: failed to load %s\n", artifact.c_str());
        return 1;
    }

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return 1;
    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if (bind(srv, (sockaddr*)&addr, sizeof(addr)) < 0) return 1;
    if (listen(srv, 4) < 0) return 1;

    socklen_t alen = sizeof(addr);
    if (getsockname(srv, (sockaddr*)&addr, &alen) < 0) return 1;
    int bound_port = ntohs(addr.sin_port);
    std::printf("READY %d %d %d\n", bound_port, pol.obs_size, pol.actions);
    std::fflush(stdout);

    std::vector<float> obs(pol.obs_size);
    std::vector<float> out(pol.actions + 1);

    for (;;) {
        int cli = accept(srv, nullptr, nullptr);
        if (cli < 0) break;
        int nodelay = 1;
        setsockopt(cli, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
        uint8_t cmd = 0;
        while (recv_all(cli, &cmd, 1)) {
            if (cmd == 0) {
                pol.reset();
                uint8_t ok = 1;
                if (!send_all(cli, &ok, 1)) break;
            } else if (cmd == 1) {
                if (!recv_all(cli, obs.data(), (size_t)pol.obs_size * sizeof(float))) break;
                pol.step(obs.data(), out.data());
                if (!send_all(cli, out.data(), (size_t)(pol.actions + 1) * sizeof(float))) break;
            } else {
                break;
            }
        }
        close(cli);
        break; /* one episode per server instance */
    }
    close(srv);
    return 0;
}
