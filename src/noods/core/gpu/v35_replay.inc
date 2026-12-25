    // Split replay only at the two command boundaries needed to certify a view.
    using namespace live35;
    struct Events {
        U start, cut, generation;
        View *view;
    } events35;
    auto begin35 = [this](int slot, int how, Events &events) __attribute__((noinline)) -> U {
        const B *c = recCmd[slot];
        const U *w = recWord[slot];
        U n = recNC[slot];
        if (during == this && current() && how == REPLAY_IN && !skimPlane && !geomFlags && !vertexCountIn &&
            !polygonCountIn && n > 576 && n <= 8192 && recNW[slot] <= 8192 && recHasDlRef[slot] &&
            !Settings::highRes3D && nds_geom_ws == 1 && nds_dlcull == 1 && nds_dlquads == 1 && nds_geomfold == 1 &&
            active(c, n, w, recNW[slot], paramCounts)) {
            U first = 0;
            while (first < n && c[first] < 0x20) first++;
            for (U j = n - 576; j > first; j--)
                if (c[j] == 0x10 && c[j + 1] == 0x16) {
                    U k = j;
                    while (k < n && c[k] != 64 && U(c[k]) - 35u >= 6u && c[k] != 254 && c[k] != 80) k++;
                    if (k < n && c[k] == 64) {
                        events = {first, j, epoch, nullptr};
                        return first;
                    }
                    break;
                }
        }

        return ~0u;
    };
    // Return the next boundary, ~0u for ordinary replay or zero to
    // resume directly at the cut. The cut always precedes the end.
    auto step35 = [this, slot, &events35](U i, const U *w, U limit) __attribute__((noinline)) -> U {
        // Recheck the loan before following a view saved at the first event.
        if (!current() || events35.generation != epoch) return ~0u;
        static_assert(offsetof(Snap, clip) == 388 && offsetof(Snap, coordinateStack) == 452 &&
                          sizeof(Matrix) == 64 && offsetof(Snap, directionStack) == 2500 && sizeof(Snap) == 5024 &&
                          offsetof(Snap, gxStat) == 4548,
                      "prefix snapshot");
        // Pack [0,516), directionStack[0] and [gxStat,end) as 264 words.
        // Each payload contains a count, pairs of (word index, replacement)
        // against a fixed basis, vertex tokens, polygon tokens and a raw tail.
        static Snap scratch35{};
        auto restore35 = [&](View &v) __attribute__((noinline)) -> bool {
            if (!pref) return false;
            Entry35 &e = pref->memo[&v - mem->views];
            if (!e.payload) return false;
            U id = 1 + (&v - mem->views);
            bool canDefer = v.pre >= 1 &&
                (v35_cached(id) || (&v == lastPublished && lastPublishedOwner == this)) &&
                r3df_direct && !nds_r3d_watch &&
                ((r3df_cuts & (R3DF_CUT_SCAN | R3DF_CUT_FUSE)) == (R3DF_CUT_SCAN | R3DF_CUT_FUSE)) &&
                !core->gpu3DRenderer.noodsRaster &&
                (core->gpu3DRenderer.modeOverride >= 0 ? core->gpu3DRenderer.modeOverride : nds_r3d_mode) == R3D_MODE_FAST &&
                (core->gpu3DRenderer.readDisp3DCnt() & 0xA8u) == 0x28u;
            if (!canDefer) return false;
            const U *q = (const U *)(const void *)e.payload;
            U *state = mem->normalized;
            memcpy(state, pref->basis, sizeof pref->basis);
            U edits = *q++;
            const B *data = (const B *)(q + 2 * edits);
            if (((const _Polygon *)(const void *)data)->wBuffer) return false;
            while (edits--) {
                state[q[0]] = q[1];
                q += 2;
            }
            memcpy(&scratch35, state, 516);
            memcpy(&scratch35.directionStack[0], state + 129, 64);
            memcpy(&scratch35.gxStat, state + 145, 476);
#define RESTORE35(f)                                                                                               \
    if (offsetof(Snap, f) < 452 || offsetof(Snap, f) >= 4548) memcpy(&f, &scratch35.f, sizeof(f));
            GEOM_SNAP_FIELDS(RESTORE35) GEOM_LIGHT_STALE(); GEOM_DIR_STALE(); GEOM_CLIP_STALE();
#undef RESTORE35
            coordinateStack[0] = scratch35.coordinateStack[0];
            directionStack[0] = scratch35.directionStack[0];
            int inIdx = (polygonsIn == polygons2) ? 1 : 0;
            if (deferred[inIdx].gpu == this) {
                Deferred35 &old = deferred[inIdx];
                pushStale(inIdx, old.v, old.pre, old.pv, old.vEnd, old.pEnd, old.ws);
                old.gpu = nullptr;
            }
            // Copy polygon[0] (32 B) for r3df_frame's !c->polys->wBuffer gate, plus the tiny unprojected tail.
            memcpy(polygonsIn, data, 32);
            if (e.high > v.pv) memcpy(verticesIn + v.pv, data + 32, 24 * (e.high - v.pv));
            deferred[inIdx] = {this, &v, verticesIn, polygonsIn, v.pre, v.pv, e.high, v.pre, e.ws};
            deferredCur = inIdx;
            WsSide &d = wsSide;
            int k = d.buf[0] == polygonsIn ? 0 : d.buf[1] == polygonsIn ? 1 : d.buf[0] == polygonsOut ? 1 : 0;
            d.buf[k] = polygonsIn;
            d.n[k] = v.pre;
            skipWsPre = v.pre;
            return true;
        };
        auto save35 = [&](View &v) __attribute__((noinline)) {
            int k = wsSide.buf[0] == polygonsIn ? 0 : wsSide.buf[1] == polygonsIn ? 1 : -1;
            if (full35 || k < 0 || wsSide.n[k] < v.pre || high < v.vc || high > 6144 || high - v.pv > maxTail35)
                return;
            if (!pref) {
                B *p = take35(sizeof(Prefix35));
                if (!p) return;
                pref = new (p) Prefix35{};
            }
            Entry35 &e = pref->memo[&v - mem->views];
            if (e.seen) return;
            e.seen = 1;
            B ws = wsSide.ws[k][0];
            for (U i = 1; i < v.pre; i++)
                if (B(wsSide.ws[k][i]) != ws) return;
#define SAVE35(f)                                                                                                  \
    if (offsetof(Snap, f) < 452 || offsetof(Snap, f) >= 4548) memcpy(&scratch35.f, &f, sizeof(f));
            GEOM_SNAP_FIELDS(SAVE35)
#undef SAVE35
            scratch35.coordinateStack[0] = coordinateStack[0];
            U *state = mem->normalized;
            memcpy(state, &scratch35, 516);
            memcpy(state + 129, &directionStack[0], 64);
            memcpy(state + 145, &scratch35.gxStat, 476);
            if (!pref->hasBasis) memcpy(pref->basis, state, sizeof pref->basis);
            U *begin = state + stateWords, *q = begin + 1;
            for (U j = 0; j < stateWords; j++)
                if (pref->basis[j] != state[j]) {
                    *q++ = j;
                    *q++ = state[j];
                }
            *begin = (q - begin - 1) / 2;
            U headBytes = 4 * (U)(q - begin);
            U tailBytes = 24 * (high - v.pv);
            B *p = take35(headBytes + 32 + tailBytes);
            if (!p) return;
            memcpy(p, begin, headBytes);
            _Polygon p0 = polygonsIn[0];
            p0.wShift = (int8_t)ws;
            memcpy(p + headBytes, &p0, 32);
            if (tailBytes) memcpy(p + headBytes + 32, verticesIn + v.pv, tailBytes);
            e = {p, (H)high, ws, 1};
            pref->hasBasis = true;
        };
        U start35 = events35.start, cut35 = events35.cut;
        if (i == cut35) {
            View *view35 = events35.view;
            if (view35 && !skimPlane && !geomFlags && polygonCountIn && polygonCountIn < 2048 &&
                vertexCountIn < 6100 && processCount <= vertexCountIn && vertexCount >= 3 + (polygonType & 1)) {
                View &v = *view35;
                if (!v.pre) {
                    v.pre = polygonCountIn;
                    v.pv = processCount;
                    v.vc = vertexCountIn;
                }
                if (v.pre == polygonCountIn && v.pv == processCount && v.vc == vertexCountIn) {
                    pending = &v;
                    save35(v);
                }
            }

            high = ~0u;
            return ~0u;
        }
        const B *c = recCmd[slot], *cp = c + start35;
        auto guard35 = [&]() -> View * {
            if (!clipDirty || (gxStat & 0x1f00) || vertexCountIn || polygonCountIn || processCount || vertexCount ||
                skimPlane || geomFlags || limit <= cut35)
                return nullptr;
            if (!start()) return nullptr;
            // Only dirty clip, dead saved vertex offset, and stacks whose
            // reads are proven local can differ in the input.
#define TAKE35(f)                                                                                                  \
    if (offsetof(Snap, f) < 388 || offsetof(Snap, f) >= 4548) memcpy(&scratch35.f, &f, sizeof(f));
            GEOM_SNAP_FIELDS(TAKE35)
#undef TAKE35
            scratch35.savedPolygon.vertices = 0;
            scratch35.gxStat = 0;
            U input = 0;
            for (; input < ninitial; input++)
                if (!memcmp(mem->initial[input], &scratch35, 388) &&
                    !memcmp(mem->initial[input] + 388, &scratch35.gxStat, 476))
                    break;
            if (input == ninitial) {
                if (ninitial == 4) return nullptr;
                memcpy(mem->initial[input], &scratch35, 388);
                memcpy(mem->initial[input] + 388, &scratch35.gxStat, 476);
                ninitial++;
            }
            if (bank != this) {
                bank = this;
                memset(mem->slots, 0, sizeof mem->slots);
            }
            U m = 0, nDl = 0, available = recNW[slot] - (w - recWord[slot]);
            if (available > 8192) return nullptr;
            H *dlOff = mem->dlOff;
            U *dlNorm = mem->dlNorm;
            for (U j = start35; j < cut35; j++) {
                U cmd = c[j];
                if (__builtin_expect(cmd == REC_CMD_DL_REF, 0)) {
                    if (m >= 5504 || m >= available || nDl >= 512 || !(w[m] & DL_REF_TAG)) return nullptr;
                    U id = w[m] & ~DL_REF_TAG;
                    if (id >= dlN || id >= 256) return nullptr;
                    U code = mem->slots[id];
                    if (!code) {
                        auto &e = dlEntries[id];
                        code = intern(id, dlCmds + e.cmdOff, e.nCmds, dlWords + e.wordOff, e.nWordsUnp, e.flags,
                                      e.nChunks);
                        if (!code) return nullptr;
                    }
                    dlOff[nDl] = (H)m;
                    dlNorm[nDl] = code | DL_REF_TAG;
                    nDl++;
                }
                U pc = paramCounts[cmd];
                m += pc ? pc : 1;
            }
            if (m > 5504 || m > available) return nullptr;
            return lookup(cp, w, cut35 - start35, m, dlOff, dlNorm, nDl, paramCounts, matrixMode, gxStat, input);
        };

        events35.view = guard35();
        View *v = events35.view;
        if (!v) return ~0u;
        if (restore35(*v)) {
            pending = v;
            return 0;
        }
        if (!full35) high = 0;
        return cut35;
    };
    U event35 = during == this ? begin35(slot, how, events35) : ~0u;
