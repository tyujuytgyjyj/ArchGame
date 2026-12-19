#include "flight/FlightModel.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>

namespace ag::flight {

static float sstep(float a, float b, float x) {
    float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

// ------------------------------------------------------------------ ISA --

Atmosphere isa(float h) {
    h = std::clamp(h, -500.0f, 30000.0f);
    const float R = 287.053f;
    Atmosphere a;
    if (h <= 11000.0f) {
        a.T = 288.15f - 0.0065f * h;
        a.p = kP0 * std::pow(a.T / 288.15f, 5.25588f);
    } else {
        a.T = 216.65f;
        a.p = 22632.06f * std::exp(-kG * (h - 11000.0f) / (R * a.T));
    }
    a.rho = a.p / (R * a.T);
    a.a = std::sqrt(1.4f * R * a.T);
    return a;
}

float casFromTas(float tas, float h) {
    Atmosphere at = isa(h);
    float M = tas / at.a;
    float qc;
    if (M < 1) qc = at.p * (std::pow(1 + 0.2f * M * M, 3.5f) - 1);
    else qc = at.p * (166.92158f * std::pow(M, 7.0f) / std::pow(7 * M * M - 1, 2.5f) - 1);   // Rayleigh pitot
    float r = qc / kP0 + 1;
    return kA0 * std::sqrt(5.0f * (std::pow(r, 2.0f / 7.0f) - 1));
}

// --------------------------------------------------------------- loader --

namespace {
struct Line {
    std::string cmd;
    std::vector<std::string> pos;
    std::map<std::string, std::string> kv;
};
bool parseVec(const std::string& s, Vec3& v) {
    float a, b, c;
    if (std::sscanf(s.c_str(), "%f,%f,%f", &a, &b, &c) != 3) return false;
    v = Vec3(a, b, c);
    return true;
}
}  // namespace

bool AircraftDef::load(const std::string& path, std::string& err) {
    std::ifstream f(path);
    if (!f) { err = "cannot open " + path; return false; }
    file = path;
    std::string raw;
    int ln = 0;
    std::map<std::string, int> foilIdx;
    auto fail = [&](const std::string& m) { err = path + ":" + std::to_string(ln) + ": " + m; return false; };
    while (std::getline(f, raw)) {
        ++ln;
        size_t h = raw.find('#');
        if (h != std::string::npos) raw = raw.substr(0, h);
        std::istringstream is(raw);
        Line L;
        if (!(is >> L.cmd)) continue;
        std::string tok;
        while (is >> tok) {
            size_t e = tok.find('=');
            if (e == std::string::npos) L.pos.push_back(tok);
            else L.kv[tok.substr(0, e)] = tok.substr(e + 1);
        }
        auto num = [&](const std::string& k, float d) {
            auto it = L.kv.find(k);
            return it == L.kv.end() ? d : std::stof(it->second);
        };
        auto vec = [&](const std::string& k, Vec3 d) {
            auto it = L.kv.find(k);
            Vec3 v = d;
            if (it != L.kv.end() && !parseVec(it->second, v)) throw std::runtime_error("bad vector for " + k);
            return v;
        };
        auto str = [&](const std::string& k, const std::string& d) {
            auto it = L.kv.find(k);
            return it == L.kv.end() ? d : it->second;
        };
        auto p = [&](size_t i) { return i < L.pos.size() ? std::stof(L.pos[i]) : 0.0f; };
        try {
            const float D = kDeg2Rad;
            if (L.cmd == "name") {
                name.clear();
                for (size_t i = 0; i < L.pos.size(); ++i) name += (i ? " " : "") + L.pos[i];
            } else if (L.cmd == "mass_empty") massEmpty = p(0);
            else if (L.cmd == "fuel") { fuelMax = p(0); fuelStart = L.pos.size() > 1 ? p(1) : p(0); }
            else if (L.cmd == "inertia") { inertia = Vec3(p(0), p(1), p(2)); refMass = L.pos.size() > 3 ? p(3) : massEmpty + fuelStart; }
            else if (L.cmd == "iyz") iyz = p(0);
            else if (L.cmd == "g_limit") { gLimit = p(0); gLimitNeg = p(1); }
            else if (L.cmd == "flap_speed") flapSpeed = p(0);
            else if (L.cmd == "gear_speed") gearSpeed = p(0);
            else if (L.cmd == "stiffen_q") stiffenQ = p(0);
            else if (L.cmd == "vne") vne = p(0);
            else if (L.cmd == "fbw") { fbw = true; fbwAlphaMax = p(0); fbwRollRate = p(1); }
            else if (L.cmd == "airbrake") { airbrakeArea = p(0); airbrakeCd = p(1); }
            else if (L.cmd == "fuse_drag") { fuseCd = p(0); fuseSide = p(1); }
            else if (L.cmd == "parasite_cda") extraCdA = p(0);
            else if (L.cmd == "canopy") { canopyZ = p(0); canopyLen = p(1); canopyW = p(2); canopyH = p(3); canopyY = p(4); }
            else if (L.cmd == "eye") eye = Vec3(p(0), p(1), p(2));
            else if (L.cmd == "paint") { paint = Vec3(p(0), p(1), p(2)); paintGloss = p(3); }
            else if (L.cmd == "wreck_radius") wreckRadius = p(0);
            else if (L.cmd == "station") fuselage.push_back({p(0), p(1), p(2), p(3)});
            else if (L.cmd == "airfoil") {
                Airfoil a;
                a.name = str("name", "foil" + std::to_string(airfoils.size()));
                a.cla = num("cla", 6.0f);
                a.alpha0 = num("a0", 0) * D;
                a.clmax = num("clmax", 1.4f);
                a.clmin = num("clmin", -1.0f);
                a.stallWidth = num("width", 3.5f) * D;
                a.cd0 = num("cd0", 0.007f);
                a.cdk = num("cdk", 0.004f);
                a.cm0 = num("cm", 0);
                a.mcrit = num("mcrit", 0.72f);
                foilIdx[a.name] = (int)airfoils.size();
                airfoils.push_back(a);
            } else if (L.cmd == "surface") {
                Surface s;
                s.name = str("name", "surface" + std::to_string(surfaces.size()));
                s.pos = vec("pos", Vec3());
                s.normal = normalize(vec("normal", Vec3(0, 1, 0)));
                s.area = num("area", 1);
                s.chord = num("chord", 1);
                s.ar = num("ar", std::max(0.5f, s.area / (s.chord * s.chord)));
                s.incidence = num("incidence", 0) * D;
                s.oswald = num("e", 0.8f);
                std::string fn = str("airfoil", "");
                if (!fn.empty()) {
                    auto it = foilIdx.find(fn);
                    if (it == foilIdx.end()) return fail("unknown airfoil " + fn);
                    s.airfoil = it->second;
                }
                std::string c = str("control", "none");
                s.control = c == "aileron" ? Ctl::Aileron : c == "elevator" ? Ctl::Elevator : c == "rudder" ? Ctl::Rudder
                          : c == "flap" ? Ctl::Flap : c == "airbrake" ? Ctl::Airbrake : Ctl::None;
                s.ctlSign = num("sign", 1);
                s.cf = num("cf", 0.25f);
                s.dmaxUp = num("up", 20);
                s.dmaxDown = num("down", 20);
                s.flapDcl = num("flap_dcl", 0);
                s.flapDcd = num("flap_dcd", 0);
                s.tail = num("tail", 0) > 0.5f;
                s.propwash = num("propwash", 0);
                s.mesh = num("mesh", 1) > 0.5f;
                s.taper = num("taper", 0.6f);
                s.sweep = num("sweep", 0);
                s.thickness = num("thick", 0.12f);
                s.color = vec("color", paint);
                surfaces.push_back(s);
            } else if (L.cmd == "engine") {
                Engine e;
                e.type = str("type", "piston") == "jet" ? Engine::Type::Jet : Engine::Type::Piston;
                e.pos = vec("pos", Vec3());
                e.axis = normalize(vec("axis", Vec3(0, 0, 1)));
                if (L.kv.count("power_hp")) e.powerW = num("power_hp", 1000) * 745.7f;
                e.critAlt = num("crit_alt", 0);
                e.rpmMax = num("rpm", 3000);
                e.propDiameter = num("prop_d", 3.4f);
                e.propInertia = num("prop_inertia", 40);
                e.propEff = num("prop_eff", 0.85f);
                e.propGear = num("prop_gear", 0.479f);
                e.propSpin = (int)num("spin", 1);
                e.blades = (int)num("blades", 4);
                e.thrustMil = num("thrust_kn", 76) * 1000.0f;
                e.thrustAB = num("ab_kn", 0) * 1000.0f;
                e.spool = num("spool", 3.5f);
                e.tsfc = num("tsfc", 0.76f);
                e.tsfcAB = num("tsfc_ab", 1.95f);
                e.bsfc = num("bsfc", 0.27f);
                e.nozzleR = num("nozzle_r", 0.5f);
                e.ram1 = num("ram1", 0.2f);
                e.ram2 = num("ram2", 0.25f);
                e.maxQ = num("max_q", 0);
                engines.push_back(e);
            } else if (L.cmd == "gear") {
                Gear g;
                g.name = str("name", "gear" + std::to_string(gear.size()));
                g.pos = vec("pos", Vec3());
                g.rest = num("rest", 0.5f);
                g.k = num("k", 2e5f);
                g.c = num("c", 2e4f);
                g.radius = num("radius", 0.35f);
                g.width = num("width", 0.2f);
                g.brake = num("brake", 0) > 0.5f;
                g.steer = num("steer", 0) > 0.5f;
                g.steerMax = num("steer_max", 0);
                g.retract = num("retract", 1) > 0.5f;
                g.friction = num("friction", 0.8f);
                g.caster = num("caster", 0) > 0.5f;
                gear.push_back(g);
            } else if (L.cmd == "contact") {
                Contact c;
                c.pos = vec("pos", Vec3());
                c.stiffness = num("k", 4e5f);
                contacts.push_back(c);
            } else if (L.cmd == "gun") {
                Gun g;
                g.pos = vec("pos", Vec3());
                g.dir = normalize(vec("dir", Vec3(0, 0, 1)));
                g.rate = num("rate", 13);
                g.speed = num("speed", 870);
                g.damage = num("damage", 35);
                g.ammo = (int)num("ammo", 400);
                guns.push_back(g);
            } else if (L.cmd == "bombs") {
                BombBay b;
                b.pos = vec("pos", Vec3());
                b.count = (int)num("count", 2);
                b.mass = num("mass", 227);
                b.spacing = num("spacing", 0.4f);
                bombs.push_back(b);
            } else return fail("unknown command '" + L.cmd + "'");
        } catch (const std::exception& e) {
            return fail(std::string("bad value: ") + e.what());
        }
    }
    if (airfoils.empty()) airfoils.push_back(Airfoil());
    if (surfaces.empty()) { err = path + ": no surfaces"; return false; }
    // main wing = non-tail, mostly horizontal surfaces
    wingArea = 0;
    float xmin = 0, xmax = 0;
    for (const Surface& s : surfaces) {
        if (s.tail || std::fabs(s.normal.y) < 0.7f || s.control == Ctl::Airbrake) continue;
        wingArea += s.area;
        float half = s.area / std::max(0.1f, s.chord) * 0.5f;
        xmin = std::min(xmin, s.pos.x - half);
        xmax = std::max(xmax, s.pos.x + half);
    }
    span = std::max(1.0f, xmax - xmin);
    if (name.empty()) name = path;
    // the files are written with x = right wing; the simulation frame is right-handed (x = left)
    auto mx = [](Vec3& v) { v.x = -v.x; };
    for (Surface& s : surfaces) { mx(s.pos); mx(s.normal); }
    for (Engine& e : engines) { mx(e.pos); mx(e.axis); }
    for (Gear& g : gear) mx(g.pos);
    for (Contact& c : contacts) mx(c.pos);
    for (Gun& g : guns) { mx(g.pos); mx(g.dir); }
    for (BombBay& b : bombs) mx(b.pos);
    mx(eye);
    return true;
}

// ---------------------------------------------------------------- model --

float FlightModel::mass() const { return def_->massEmpty + fuel + payload; }

void FlightModel::init(const AircraftDef* def, const Vec3& p, float yaw, bool onGround, float speed) {
    def_ = def;
    pos = p;
    rot = Quat::axisAngle(Vec3(0, 1, 0), yaw);
    vel = forward() * speed;
    omega = Vec3();
    fuel = def->fuelStart;
    payload = 0;
    for (const BombBay& b : def->bombs) payload += b.count * b.mass;
    for (const Gun& g : def->guns) payload += g.ammo * 0.12f;
    gear = onGround ? 1.0f : 0.0f;
    flaps = airbrake = 0;
    elev = ail = rud = 0;
    engineRunning = true;
    rpm = onGround ? 0.0f : (def->engines.empty() ? 0.0f : def->engines[0].rpmMax);
    spool = onGround ? 0.05f : 0.8f;
    destroyed = false;
    damageWings = damageTail = damageEngine = 0;
    gearBroken.assign(def->gear.size(), false);
    strutCompression.assign(def->gear.size(), 0.0f);
    wheels_.assign(def->gear.size(), WheelContact{});
    info_.assign(def->surfaces.size(), SectionInfo{});
    wingCl_ = 0;
    // with the tail-dragger / tricycle geometry, put the wheels on the ground
    if (onGround && !def->gear.empty()) {
        float lowest = 1e9f;
        for (const Gear& g : def->gear) lowest = std::min(lowest, g.pos.y - g.rest * 0.75f - g.radius);
        // pitch so that all wheels touch (tail-draggers sit nose-high)
        float zf = -1e9f, zr = 1e9f, yf = 0, yr = 0;
        for (const Gear& g : def->gear) {
            if (std::fabs(g.pos.x) > 5.0f) continue; // ignore wingtip outriggers (e.g. B-52H)
            float bottom = g.pos.y - g.rest * 0.75f - g.radius;
            if (g.pos.z > zf) { zf = g.pos.z; yf = bottom; }
            if (g.pos.z < zr) { zr = g.pos.z; yr = bottom; }
        }
        float pitch = zf - zr > 0.5f ? std::atan2(yr - yf, zf - zr) : 0.0f;   // + = nose up
        rot = rot * Quat::axisAngle(Vec3(1, 0, 0), -pitch);
        float low = 1e9f;
        for (const Gear& g : def->gear) {
            Vec3 b = rot.rotate(Vec3(g.pos.x, g.pos.y - g.rest * 0.75f - g.radius, g.pos.z));
            low = std::min(low, b.y);
        }
        pos.y = p.y - low;
        (void)lowest;
    }
}

float FlightModel::wheelHeight(const GroundFn& ground) const {
    float best = 1e9f;
    for (const Gear& g : def_->gear) {
        Vec3 b = worldPoint(Vec3(g.pos.x, g.pos.y - g.rest - g.radius, g.pos.z));
        GroundHit h = ground(b.x, b.z);
        best = std::min(best, b.y - (h.hit ? h.y : 0.0f));
    }
    if (def_->gear.empty()) { GroundHit h = ground(pos.x, pos.z); best = pos.y - (h.hit ? h.y : 0.0f); }
    return best;
}

float FlightModel::heading() const {
    Vec3 f = forward();
    float h = std::atan2(f.x, -f.z) / kDeg2Rad;
    return h < 0 ? h + 360.0f : h;
}
float FlightModel::pitchDeg() const { return std::asin(std::clamp(forward().y, -1.0f, 1.0f)) / kDeg2Rad; }
float FlightModel::bankDeg() const {
    Vec3 f = forward(), u = up();
    Vec3 h = cross(Vec3(0, 1, 0), f);   // horizontal, pointing to the left of the nose
    if (length(h) < 1e-3f) return 0;
    h = normalize(h);
    Vec3 lvlUp = cross(f, h);            // the "up" of a wings-level aircraft with this nose
    lvlUp = normalize(lvlUp);
    // + = right wing down
    return std::atan2(-dot(u, h), dot(u, lvlUp)) / kDeg2Rad;
}

Vec3 FlightModel::inertiaMul(const Vec3& w) const {
    float k = mass() / std::max(1.0f, def_->refMass);
    Vec3 I = def_->inertia * k;
    float pyz = def_->iyz * k;
    return Vec3(I.x * w.x, I.y * w.y - pyz * w.z, -pyz * w.y + I.z * w.z);
}

Vec3 FlightModel::inertiaSolve(const Vec3& m) const {
    float k = mass() / std::max(1.0f, def_->refMass);
    Vec3 I = def_->inertia * k;
    float pyz = def_->iyz * k;
    float det = I.y * I.z - pyz * pyz;
    return Vec3(m.x / I.x, (I.z * m.y + pyz * m.z) / det, (pyz * m.y + I.y * m.z) / det);
}

void FlightModel::applyImpulse(const Vec3& wp, const Vec3& J) {
    float m = mass();
    vel += J / m;
    Vec3 rb = rot.conj().rotate(wp - pos);
    Vec3 Jb = rot.conj().rotate(J);
    omega += inertiaSolve(cross(rb, Jb));
}

void FlightModel::step(float dt, const Controls& in, const GroundFn& ground) {
    if (!def_) return;
    lastImpact_ = 0;
    int n = std::max(1, (int)std::ceil(dt / (1.0f / 240.0f)));
    float h = dt / n;
    for (int i = 0; i < n; ++i) substep(h, in, ground);
}

static float tau(float cf) { return std::clamp(1.129f * std::pow(std::max(cf, 0.02f), 0.4044f) - 0.1772f, 0.1f, 0.95f); }
static float softClamp(float x, float lim) {
    // linear up to 85 % of the limit, then a smooth saturation (rounded lift peak)
    float a = std::fabs(x), k = 0.85f * lim;
    if (a <= k) return x;
    float r = k + (lim - k) * std::tanh((a - k) / (lim - k));
    return x < 0 ? -r : r;
}

void FlightModel::substep(float dt, const Controls& in, const GroundFn& ground) {
    const AircraftDef& D = *def_;
    Atmosphere atm = isa(pos.y);
    const float m = mass();
    Quat rinv = rot.conj();
    Vec3 vb = rinv.rotate(vel);
    float V = length(vb);
    float qInf = 0.5f * atm.rho * V * V;
    float iasKmh = ias() * 3.6f;
    float M = V / atm.a;
    alpha = std::atan2(-vb.y, std::max(1e-3f, std::fabs(vb.z))) * (vb.z < 0 ? -1.0f : 1.0f);
    beta = std::atan2(vb.x, std::max(1e-3f, std::fabs(vb.z)));

    // ---- actuators (rate limited; mechanical controls stiffen at high dynamic pressure)
    float stiff = 1.0f;
    if (D.stiffenQ > 0 && qInf > D.stiffenQ) stiff = std::pow(D.stiffenQ / qInf, 0.7f);
    auto actuate = [&](float& cur, float cmd, float rate) {
        cmd = std::clamp(cmd, -stiff, stiff);
        float d = cmd - cur, mx = rate * dt;
        cur += std::clamp(d, -mx, mx);
    };
    float ctlRate = D.fbw ? 4.0f : 3.0f;   // full travel per second
    actuate(elev, std::clamp(in.pitch + in.trim * 0.35f, -1.0f, 1.0f), ctlRate);
    actuate(ail, in.roll, ctlRate);
    actuate(rud, in.yaw, ctlRate * 0.8f);
    float flapTarget = iasKmh > D.flapSpeed ? 0.0f : std::clamp(in.flaps, 0.0f, 1.0f);
    flaps += std::clamp(flapTarget - flaps, -0.25f * dt, 0.25f * dt);
    float gearTarget = in.gearDown ? 1.0f : 0.0f;
    if (wheelsOnGround_ > 0) gearTarget = 1.0f;   // weight-on-wheels interlock
    gear += std::clamp(gearTarget - gear, -0.2f * dt, 0.2f * dt);
    airbrake += std::clamp(in.airbrake - airbrake, -0.6f * dt, 0.6f * dt);

    Vec3 F, Mo;          // body frame
    Vec3 Faero, Fthr, Fgear;

    // ---- engines (thrust, torque, gyro, slipstream)
    float slip = 0, swirl = 0;
    thrust = 0;
    enginePower = 0;
    float fuelFlow = 0;
    bool fuelOk = fuel > 0;
    engineRunning = in.engineOn && fuelOk && damageEngine < 0.95f;
    for (const Engine& e : D.engines) {
        bool run = engineRunning;
        float Ve = std::max(0.0f, dot(vb, e.axis));
        if (e.type == Engine::Type::Piston) {
            float thr = std::clamp(in.throttle, 0.0f, 1.1f);
            float rpmTarget = run ? 1100.0f + (e.rpmMax - 1100.0f) * std::min(1.0f, 0.25f + thr) : 0.0f;
            if (!run) rpmTarget = std::min(e.rpmMax, Ve * 9.0f);   // windmilling
            rpm += (rpmTarget - rpm) * std::min(1.0f, dt * 1.6f);
            float pmax = e.powerW;
            if (pos.y > e.critAlt) {
                float rc = isa(e.critAlt).rho;
                pmax *= std::max(0.0f, (atm.rho / rc - 0.117f) / 0.883f);
            }
            float P = run ? pmax * (0.04f + 0.96f * std::min(thr, 1.0f)) * (thr > 1.0f ? 1.0f + (thr - 1.0f) * 1.2f : 1.0f) : 0.0f;
            P *= 1.0f - 0.8f * damageEngine;
            P *= std::clamp(rpm / e.rpmMax, 0.0f, 1.0f);
            float A = kPi * e.propDiameter * e.propDiameter * 0.25f;
            float Tstatic = 0.78f * std::cbrt(2.0f * atm.rho * A * P * P);
            // smooth minimum of the static thrust (momentum theory) and eta P / V (cruise)
            float Tcruise = e.propEff * P / std::max(Ve, 0.1f);
            float T = P > 0 ? std::pow(std::pow(std::max(Tstatic, 1.0f), -3.0f) + std::pow(std::max(Tcruise, 1.0f), -3.0f), -1.0f / 3.0f)
                            : -0.5f * atm.rho * Ve * Ve * A * 0.04f;
            // the propeller loses efficiency when the blade tips go transonic
            float tipM = std::sqrt(std::pow(rpm * e.propGear * kPi * e.propDiameter / 60.0f, 2.0f) + Ve * Ve) / atm.a;
            T *= 1.0f - 0.25f * sstep(0.88f, 1.15f, tipM);
            float wProp = std::max(1.0f, rpm * e.propGear * 2.0f * kPi / 60.0f);
            Vec3 Fe = e.axis * T;
            F += Fe;
            Fthr += Fe;
            Mo += cross(e.pos, Fe);
            // arcade keeps 15 % of the propeller's torque, precession, P-factor and swirl
            const float tame = 1.0f - 0.85f * std::clamp(in.assist, 0.0f, 1.0f);
            Mo += e.axis * (-(float)e.propSpin * P / wProp) * tame;                   // torque reaction
            Vec3 H = e.axis * ((float)e.propSpin * e.propInertia * wProp);
            Mo += cross(H, omega) * tame;                                             // gyroscopic precession
            Mo.y += (float)e.propSpin * T * std::sin(std::clamp(alpha, -0.5f, 0.5f)) * e.propDiameter * 0.08f * tame;   // P-factor: yaws left
            float vi = 0.5f * (-Ve + std::sqrt(Ve * Ve + 2.0f * std::max(T, 0.0f) / (atm.rho * A)));
            slip = std::max(slip, 2.0f * vi);
            swirl += (float)e.propSpin * std::min(0.12f, P / (std::max(Ve + 2 * vi, 5.0f) * wProp * atm.rho * A * 6.0f + 1.0f)) * tame;
            thrust += T;
            enginePower += P;
            fuelFlow += P / 1000.0f * e.bsfc / 3600.0f;
            propAngle = std::fmod(propAngle + wProp * dt, 2.0f * kPi);
        } else {
            float thr = std::clamp(in.throttle, 0.0f, 1.1f);
            float target = run ? 0.06f + 0.94f * std::min(thr, 1.0f) : 0.0f;
            float rate = (target > spool ? 1.0f / e.spool : 1.6f / e.spool) * dt;
            spool += std::clamp(target - spool, -rate, rate);
            rpm = spool * 100.0f;
            float dens = std::pow(atm.rho / kRho0, 0.78f);
            float ram = std::clamp(1.0f + e.ram1 * M + e.ram2 * M * M, 0.3f, 1.8f);
            float T = e.thrustMil * (0.02f + 0.98f * spool * spool) * dens * ram;
            float ab = (run && thr > 1.0f && spool > 0.93f && e.thrustAB > 0) ? std::min(1.0f, (thr - 1.0f) * 10.0f) : 0.0f;
            float Tab = (e.thrustAB - e.thrustMil) * ab * std::pow(atm.rho / kRho0, 0.7f) * (1.0f + 0.2f * M + 0.15f * M * M);
            T += Tab;
            // fixed (normal-shock) inlet: total pressure recovery falls above Mach 1
            if (M > 1.0f) {
                const float g = 1.4f;
                float m2 = M * M;
                float pr = std::pow((g + 1) * m2 / ((g - 1) * m2 + 2), g / (g - 1)) * std::pow((g + 1) / (2 * g * m2 - (g - 1)), 1 / (g - 1));
                T *= std::pow(pr, 1.3f);
            }
            // compressor inlet temperature and burner pressure limits (high Mach / high dynamic pressure)
            float Tt = atm.T * (1 + 0.2f * M * M);
            T *= 1.0f - 0.75f * sstep(392.0f, 412.0f, Tt);
            if (e.maxQ > 0 && qInf > e.maxQ) T *= e.maxQ / qInf;
            T *= 1.0f - 0.8f * damageEngine;
            if (!run) T = std::max(0.0f, T * spool);
            Vec3 Fe = e.axis * T;
            F += Fe;
            Fthr += Fe;
            Mo += cross(e.pos, Fe);
            thrust += T;
            enginePower += T * V;
            fuelFlow += (T - Tab) / 10.0f * e.tsfc / 3600.0f + Tab / 10.0f * e.tsfcAB / 3600.0f;
        }
    }
    fuel = std::max(0.0f, fuel - fuelFlow * dt);

    // ---- ground effect (from the wing height above the ground)
    GroundHit gc = ground(pos.x, pos.z);
    float hAgl = gc.hit ? std::max(0.0f, pos.y - gc.y) : 1e4f;
    float hb = hAgl / std::max(1.0f, D.span);
    float ge = (16 * hb) * (16 * hb) / (1 + (16 * hb) * (16 * hb));   // induced drag factor (McCormick)

    // ---- aerodynamic sections
    float wingClSum = 0, wingArea = 0;
    float downwash = 2.0f * wingCl_ / (kPi * std::max(2.0f, D.span * D.span / std::max(1.0f, D.wingArea))) * 0.9f;
    for (size_t si = 0; si < D.surfaces.size(); ++si) {
        const Surface& s = D.surfaces[si];
        const Airfoil& af = D.airfoils[(size_t)std::clamp(s.airfoil, 0, (int)D.airfoils.size() - 1)];
        SectionInfo& info = info_[si];
        info = SectionInfo{Vec3(), s.pos, 0, 0, 0, false};
        Vec3 v = vb + cross(omega, s.pos);
        if (s.propwash > 0) { v.z += s.propwash * slip; v.x += s.propwash * slip * swirl; }
        if (s.tail) v.y += downwash * std::max(0.0f, v.z);
        Vec3 n = s.normal, c(0, 0, 1);
        Vec3 sd = normalize(cross(n, c));
        Vec3 vp = v - sd * dot(v, sd);
        float V2 = dot(vp, vp);
        if (V2 < 0.25f) continue;
        float Vs = std::sqrt(V2);
        Vec3 vdir = vp / Vs;
        float q = 0.5f * atm.rho * V2;
        float a = std::atan2(-dot(vp, n), dot(vp, c)) + s.incidence;
        // control deflection
        float cmd = 0;
        switch (s.control) {
        case Ctl::Aileron: cmd = ail; break;
        case Ctl::Elevator: cmd = elev; break;
        case Ctl::Rudder: cmd = rud; break;
        default: break;
        }
        float dlt = s.ctlSign * cmd;
        float dRad = (dlt > 0 ? s.dmaxDown : s.dmaxUp) * dlt * kDeg2Rad;
        float t = s.control == Ctl::None || s.control == Ctl::Flap || s.control == Ctl::Airbrake ? 0.0f : tau(s.cf);
        // Mach: Prandtl-Glauert lift slope, shock-induced loss of lift and control power
        float Ms = Vs / atm.a;
        float cla = af.cla;
        if (Ms < 0.95f) cla /= std::sqrt(std::max(1.0f - Ms * Ms, 0.3f));
        else cla = std::min(af.cla / std::sqrt(0.3f), 4.0f / std::sqrt(std::max(Ms * Ms - 1.0f, 0.09f)));
        float shock = sstep(af.mcrit, af.mcrit + 0.18f, Ms) * (1.0f - sstep(1.05f, 1.3f, Ms));
        t *= 1.0f - 0.55f * shock;
        float k = cla / (kPi * s.ar);
        float aw = cla / (std::sqrt(1 + k * k) + k);   // Helmbold (finite wing)
        aw *= 1.0f - 0.25f * shock;
        float flapCl = s.control == Ctl::Flap ? s.flapDcl * flaps : 0.0f;
        float flapCd = s.control == Ctl::Flap ? s.flapDcd * flaps : 0.0f;
        float ae = a - af.alpha0 + t * dRad;
        float clmax = af.clmax * 0.92f + flapCl * 0.55f, clmin = af.clmin * 0.92f;
        float clLin = aw * ae + flapCl;
        float geLift = 1.0f + 0.12f * (1.0f - ge) * (std::fabs(s.normal.y) > 0.7f ? 1.0f : 0.0f);
        clLin *= geLift;
        float clAtt = softClamp(clLin, clLin >= 0 ? clmax : -clmin);
        float aPos = (clmax - flapCl) / aw, aNeg = (clmin) / aw;   // attached range (in ae)
        float sigma = std::max(sstep(aPos, aPos + af.stallWidth, ae), sstep(-aNeg, -aNeg + af.stallWidth, -ae));
        float clFp = 1.12f * std::sin(2.0f * ae);
        float cdFp = 1.28f * std::sin(ae) * std::sin(ae) + 0.02f;
        float cl = clAtt * (1 - sigma) + clFp * sigma;
        // wave drag grows with (t/c)^2: thin fighter wings go supersonic, thick ones hit a wall
        float wave = (2.2f * s.thickness * s.thickness + 0.004f) * sstep(af.mcrit, af.mcrit + 0.22f, Ms);
        if (Ms > 1.2f) wave *= std::pow(1.2f / Ms, 1.5f);   // supersonic wave drag eases off past the transonic peak
        float cdi = clAtt * clAtt / (kPi * s.oswald * s.ar) * ge;
        float cd = af.cd0 + af.cdk * clAtt * clAtt + cdi * (1 - sigma) + cdFp * sigma + flapCd + wave + 0.012f * std::fabs(dRad);
        float cm = af.cm0 - 0.06f * flapCl;   // flaps pitch the nose down a little
        // damage removes lifting area
        float area = s.area;
        if (s.tail) area *= 1.0f - 0.75f * damageTail;
        else if (std::fabs(s.normal.y) > 0.7f) area *= 1.0f - 0.6f * damageWings * (s.pos.x < 0 ? 1.0f : 0.6f);
        if (s.control == Ctl::Airbrake) {
            cl = 0;
            cd = D.airbrakeCd * airbrake;
            cm = 0;
        }
        Vec3 liftDir = normalize(cross(vdir, sd));
        Vec3 f = liftDir * (q * area * cl) - vdir * (q * area * cd);
        Vec3 mom = sd * (-q * area * s.chord * cm);
        F += f;
        Faero += f;
        Mo += cross(s.pos, f) + mom;
        info.force = f;
        info.alpha = a;
        info.cl = cl;
        info.q = q;
        info.stalled = sigma > 0.5f;
        if (!s.tail && std::fabs(s.normal.y) > 0.7f && s.control != Ctl::Airbrake) { wingClSum += cl * area; wingArea += area; }
    }
    wingCl_ = wingArea > 0 ? wingClSum / wingArea : 0;

    // ---- fuselage, extended gear, airbrake panels
    if (V > 0.5f) {
        Vec3 vdir = vb / V;
        float fa = 0;
        float sideZ = 0, sideW = 0;
        for (const FuseStation& st : D.fuselage) {
            fa = std::max(fa, kPi * st.w * st.h);
            sideZ += st.z * st.h;
            sideW += st.h;
        }
        sideZ = sideW > 0 ? sideZ / sideW : 0;
        float cd = D.fuseCd * (1.0f + 3.0f * std::fabs(std::sin(beta)) + 2.0f * std::fabs(std::sin(alpha)));
        cd += 0.15f * sstep(0.8f, 1.08f, M) * (M > 1.2f ? std::pow(1.2f / M, 1.5f) : 1.0f);   // fuselage transonic drag rise
        cd += D.extraCdA / std::max(fa, 0.1f);
        Vec3 fd = vdir * (-qInf * fa * cd);
        // side force from sideslip (fuselage is destabilising in yaw: applied ahead of the CG)
        float cy = -0.9f * std::sin(beta) * std::cos(beta);
        Vec3 fs = Vec3(1, 0, 0) * (qInf * D.fuseSide * cy);
        float gearDrag = gear * qInf * 0.18f * (float)D.gear.size();
        Vec3 fg = vdir * -gearDrag;
        F += fd + fs + fg;
        Faero += fd + fs + fg;
        Mo += cross(Vec3(0, 0, sideZ + 0.6f), fs);
        Mo += cross(Vec3(0, -0.8f, 0), fg);
        if (D.airbrakeArea > 0 && airbrake > 0.01f) {
            Vec3 fb = vdir * (-qInf * D.airbrakeArea * D.airbrakeCd * airbrake);
            F += fb;
            Faero += fb;
        }
        // aerodynamic damping of the whole airframe (fuselage, nacelles: not covered by sections)
        Mo += Vec3(-omega.x * qInf * fa * 1.5f, -omega.y * qInf * fa * 1.5f, -omega.z * qInf * fa * 0.2f) * 0.1f;
    }

    // ---- gear and hard points (forces in world frame, converted to body)
    Vec3 Fw, Mw;   // world force, world moment about the CG
    wheelsOnGround_ = 0;
    Vec3 upW = up(), fwdW = forward();
    for (size_t gi = 0; gi < D.gear.size(); ++gi) {
        const Gear& g = D.gear[gi];
        WheelContact& wc = wheels_[gi];
        wc.valid = false;
        strutCompression[gi] = 0;
        if (gearBroken[gi] || (g.retract && gear < 0.9f)) continue;
        Vec3 top = pos + rot.rotate(g.pos);
        Vec3 down = -upW;
        Vec3 bottom = top + down * (g.rest + g.radius);
        GroundHit gh = ground(bottom.x, bottom.z);
        if (!gh.hit) continue;
        // distance along the strut to the ground plane
        float denom = dot(down, gh.normal);
        if (denom > -0.2f) continue;
        float distToGround = (gh.y - top.y) * gh.normal.y / -denom;   // approximate for gentle slopes
        float x = (g.rest + g.radius) - std::fabs(distToGround);
        if (top.y - gh.y < 0) x = g.rest + g.radius + (gh.y - top.y);
        if (x <= 0) continue;
        Vec3 r = rot.rotate(g.pos) + down * (g.rest + g.radius - x);
        Vec3 cp = pos + r;
        Vec3 vc = vel + rot.rotate(cross(omega, g.pos));
        float xdot = -dot(vc, gh.normal);
        float xs = std::min(x, g.rest);
        float N = g.k * xs + g.c * xdot;
        if (x > g.rest) N += g.k * 20.0f * (x - g.rest) + g.c * 2.0f * xdot;   // bottomed out
        N = std::max(0.0f, N);
        lastImpact_ = std::max(lastImpact_, xdot);
        if (N > m * kG * 7.0f || (xdot > 5.5f && x > g.rest * 0.8f)) { gearBroken[gi] = true; continue; }
        strutCompression[gi] = xs / g.rest;
        // tyre frame
        Vec3 fw = fwdW - gh.normal * dot(fwdW, gh.normal);
        fw = length(fw) > 1e-3f ? normalize(fw) : Vec3(0, 0, 1);
        if (g.steer) {
            // nose wheel turns with the rudder pedals, a tail wheel the other way (it is behind the CG)
            float st = -in.yaw * g.steerMax * kDeg2Rad * std::clamp(1.2f - V / 40.0f, 0.15f, 1.0f) * (g.pos.z > 0 ? 1.0f : -1.0f);
            fw = Quat::axisAngle(gh.normal, st).rotate(fw);
        }
        Vec3 sw = normalize(cross(gh.normal, fw));
        float vl = dot(vc, fw), vs = dot(vc, sw);
        float mu = g.friction * gh.friction;
        float roll = gh.rolling * N * std::tanh(vl / 0.3f);
        float brk = g.brake ? std::clamp(in.brake, 0.0f, 1.0f) * 0.75f * mu * N * std::tanh(vl / 0.4f) : 0.0f;
        float latMu = g.caster ? 0.02f * mu : mu;   // a free-castering wheel gives almost no side force
        float Flat = -std::clamp(vs * N * 0.9f, -latMu * N, latMu * N);
        Vec3 FcNoBrk = gh.normal * N - fw * roll + sw * Flat;
        Vec3 FcBrk   = -fw * brk;
        Vec3 Fc      = FcNoBrk + FcBrk;
        Fw += Fc;
        // Arcade mode ONLY: prevent taildraggers (P-51D) from nosing over under heavy braking
        // while preserving 100% braking stopping force. Realistic/Simulator keeps full nose-over torque!
        if (in.assist > 0.5f && brk > 0.0f && g.pos.z > 0.05f) {
            Mw += cross(r, FcNoBrk) + cross(r, FcBrk) * 0.12f;
        } else {
            Mw += cross(r, Fc);
        }
        Fgear += rinv.rotate(Fc);
        ++wheelsOnGround_;
        wc.valid = true;
        wc.p = cp;
        wc.load = N;
        wc.slip = std::clamp(std::fabs(vs) / (std::fabs(vl) + 1.0f) + (brk > 0 ? std::fabs(brk) / std::max(1.0f, mu * N) * 0.5f : 0.0f), 0.0f, 1.0f);
        wc.width = g.width;
    }
    auto hardPoint = [&](const Vec3& bp, float stiffness) {
        Vec3 r = rot.rotate(bp);
        Vec3 p = pos + r;
        GroundHit gh = ground(p.x, p.z);
        if (!gh.hit || p.y >= gh.y) return;
        float d = gh.y - p.y;
        Vec3 vc = vel + rot.rotate(cross(omega, bp));
        float vn = -dot(vc, gh.normal);
        lastImpact_ = std::max(lastImpact_, vn);
        float N = std::max(0.0f, stiffness * d + stiffness * 0.08f * vn);
        Vec3 vt = vc + gh.normal * vn;
        float vtl = length(vt);
        float mu = gh.water ? 0.25f : 0.55f;
        Vec3 Ft = vtl > 1e-3f ? vt * (-std::min(mu * N, vtl * N) / vtl) : Vec3();
        if (gh.water) Ft += vc * (-m * 0.2f);   // ditching: the water grabs the airframe
        Vec3 Fc = gh.normal * N + Ft;
        Fw += Fc;
        Mw += cross(r, Fc);
    };
    for (const Contact& c : D.contacts) hardPoint(c.pos, c.stiffness * m / 4000.0f);
    // retracted / broken gear: the belly takes it
    for (size_t gi = 0; gi < D.gear.size(); ++gi)
        if (gearBroken[gi] || (D.gear[gi].retract && gear < 0.9f)) hardPoint(D.gear[gi].pos, 3e5f * m / 4000.0f);

    // ---- integrate
    Vec3 Fworld = rot.rotate(F) + Fw;
    Vec3 Mbody = Mo + rinv.rotate(Mw);
    totalForce = F + rinv.rotate(Fw);
    totalMoment = Mbody;
    aeroForce = Faero;
    thrustForce = Fthr;
    gearForce = Fgear;
    Vec3 acc = Fworld / m + Vec3(0, -kG, 0);
    gLoad = dot(Fworld / m, upW) / kG;
    vel += acc * dt;
    pos += vel * dt;
    Vec3 wdot = inertiaSolve(Mbody - cross(omega, inertiaMul(omega)));
    omega += wdot * dt;
    float wl = length(omega);
    if (wl > 25.0f) omega = omega * (25.0f / wl);
    if (wl > 1e-7f) rot = normalize(rot * Quat::axisAngle(omega / wl, wl * dt));
    // overspeed / overstress
    float g = gLoad;
    if (!D.fbw && (g > D.gLimit * 1.5f || g < D.gLimitNeg * 1.5f)) damageWings = std::min(1.0f, damageWings + dt * 2.0f);
    if (iasKmh > D.vne * 1.08f) damageTail = std::min(1.0f, damageTail + dt * 0.5f);
    if (gear > 0.5f && iasKmh > D.gearSpeed * 1.25f) {
        for (size_t gi = 0; gi < D.gear.size(); ++gi)
            if (D.gear[gi].retract) gearBroken[gi] = true;
    }
}

}  // namespace ag::flight
