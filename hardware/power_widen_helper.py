#!/usr/bin/env python3
"""
DRC-safe post-routing Power Track Widener & Dock +5V_CART Bottom Copper Pour helper.
Widens any unlocked narrow Power-class tracks routed at neck width by Freerouting up to
0.60mm / 0.50mm / 0.35mm wherever >=0.155mm copper clearance to foreign nets holds.
"""

import math
import pcbnew


def _seg_dist(ax, ay, bx, by, cx, cy, dx, dy) -> float:
    def pt_seg(px, py, x1, y1, x2, y2):
        vx, vy = x2 - x1, y2 - y1
        l2 = vx * vx + vy * vy
        if l2 < 1e-12:
            return math.hypot(px - x1, py - y1)
        t = max(0.0, min(1.0, ((px - x1) * vx + (py - y1) * vy) / l2))
        return math.hypot(px - (x1 + t * vx), py - (y1 + t * vy))

    def ccw(x1, y1, x2, y2, x3, y3):
        return (x2 - x1) * (y3 - y1) - (y2 - y1) * (x3 - x1)

    d1 = ccw(ax, ay, bx, by, cx, cy)
    d2 = ccw(ax, ay, bx, by, dx, dy)
    d3 = ccw(cx, cy, dx, dy, ax, ay)
    d4 = ccw(cx, cy, dx, dy, bx, by)
    if ((d1 > 0 and d2 < 0) or (d1 < 0 and d2 > 0)) and ((d3 > 0 and d4 < 0) or (d3 < 0 and d4 > 0)):
        return 0.0
    return min(
        pt_seg(ax, ay, cx, cy, dx, dy),
        pt_seg(bx, by, cx, cy, dx, dy),
        pt_seg(cx, cy, ax, ay, bx, by),
        pt_seg(dx, dy, ax, ay, bx, by),
    )


def widen_power_tracks(board: pcbnew.BOARD, power_nets, min_clear_mm: float = 0.160):
    pnets = set(power_nets) - {"+5V_HDMI"}
    obs = {pcbnew.F_Cu: [], pcbnew.B_Cu: []}

    for fp in board.GetFootprints():
        for p in fp.Pads():
            if p.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH:
                # Locating-peg hole: the board rule is 0.18 mm to its edge, a little more than copper clearance
                hx, hy = pcbnew.ToMM(p.GetPosition().x), pcbnew.ToMM(p.GetPosition().y)
                for lyr in (pcbnew.F_Cu, pcbnew.B_Cu):
                    obs[lyr].append(("seg", "", hx, hy, hx, hy, pcbnew.ToMM(p.GetDrillSizeX()) * 0.5 + 0.03, None))
                continue
            if not p.IsOnCopperLayer():
                continue
            n = p.GetNetname()
            bb = p.GetBoundingBox()
            cx, cy = pcbnew.ToMM(p.GetPosition().x), pcbnew.ToMM(p.GetPosition().y)
            rx, ry = pcbnew.ToMM(bb.GetWidth()) * 0.5, pcbnew.ToMM(bb.GetHeight()) * 0.5
            for lyr in (pcbnew.F_Cu, pcbnew.B_Cu):
                if p.IsOnLayer(lyr):
                    obs[lyr].append(("box", n, cx - rx, cy - ry, cx + rx, cy + ry, None))

    # Split >2.0mm unlocked narrow power segments 0.85mm from endpoints so trunks widen cleanly outside fine-pitch pads
    for t in list(board.GetTracks()):
        if isinstance(t, pcbnew.PCB_TRACK) and not isinstance(t, pcbnew.PCB_VIA):
            n = t.GetNetname()
            w = pcbnew.ToMM(t.GetWidth())
            if n in pnets and not t.IsLocked() and w < 0.49:
                x1, y1 = pcbnew.ToMM(t.GetStart().x), pcbnew.ToMM(t.GetStart().y)
                x2, y2 = pcbnew.ToMM(t.GetEnd().x), pcbnew.ToMM(t.GetEnd().y)
                L = math.hypot(x2 - x1, y2 - y1)
                if L > 2.0:
                    ux, uy = (x2 - x1) / L, (y2 - y1) / L
                    pA = (x1 + 0.85 * ux, y1 + 0.85 * uy)
                    pB = (x2 - 0.85 * ux, y2 - 0.85 * uy)
                    lyr, net_item = t.GetLayer(), t.GetNet()
                    board.Remove(t)
                    for (sx, sy), (ex, ey) in [((x1, y1), pA), (pA, pB), (pB, (x2, y2))]:
                        nt = pcbnew.PCB_TRACK(board)
                        nt.SetLayer(lyr)
                        nt.SetNet(net_item)
                        nt.SetWidth(pcbnew.FromMM(w))
                        nt.SetStart(pcbnew.VECTOR2I(pcbnew.FromMM(sx), pcbnew.FromMM(sy)))
                        nt.SetEnd(pcbnew.VECTOR2I(pcbnew.FromMM(ex), pcbnew.FromMM(ey)))
                        board.Add(nt)

    for item in board.GetTracks():
        n = item.GetNetname()
        if isinstance(item, pcbnew.PCB_VIA):
            vx, vy = pcbnew.ToMM(item.GetPosition().x), pcbnew.ToMM(item.GetPosition().y)
            vr = pcbnew.ToMM(item.GetWidth(pcbnew.F_Cu)) * 0.5
            for lyr in (pcbnew.F_Cu, pcbnew.B_Cu):
                obs[lyr].append(("seg", n, vx, vy, vx, vy, vr, item))
        elif isinstance(item, pcbnew.PCB_TRACK):
            lyr = item.GetLayer()
            if lyr in obs:
                x1, y1 = pcbnew.ToMM(item.GetStart().x), pcbnew.ToMM(item.GetStart().y)
                x2, y2 = pcbnew.ToMM(item.GetEnd().x), pcbnew.ToMM(item.GetEnd().y)
                obs[lyr].append(("seg", n, x1, y1, x2, y2, pcbnew.ToMM(item.GetWidth()) * 0.5, item))

    def clear_at(lyr, n, ax, ay, bx, by, cr):
        for o in obs[lyr]:
            if o[1] == n:
                continue
            if o[0] == "seg":
                if _seg_dist(ax, ay, bx, by, o[2], o[3], o[4], o[5]) - cr - o[6] < min_clear_mm:
                    return False
            else:
                _, _, x0, y0, x1, y1, _ = o
                if (x0 <= ax <= x1 and y0 <= ay <= y1) or (x0 <= bx <= x1 and y0 <= by <= y1):
                    return False
                d = min(
                    _seg_dist(ax, ay, bx, by, x0, y0, x1, y0),
                    _seg_dist(ax, ay, bx, by, x1, y0, x1, y1),
                    _seg_dist(ax, ay, bx, by, x1, y1, x0, y1),
                    _seg_dist(ax, ay, bx, by, x0, y1, x0, y0),
                ) - cr
                if d < min_clear_mm:
                    return False
        return True

    for lyr in (pcbnew.F_Cu, pcbnew.B_Cu):
        for k, o in enumerate(list(obs[lyr])):
            if o[0] != "seg" or not isinstance(o[7], pcbnew.PCB_TRACK) or isinstance(o[7], pcbnew.PCB_VIA):
                continue
            t = o[7]
            n = t.GetNetname()
            if n not in pnets or t.IsLocked() or pcbnew.ToMM(t.GetWidth()) >= 0.50:
                continue
            ax, ay, bx, by = o[2], o[3], o[4], o[5]
            for cand in (0.60, 0.50, 0.35, 0.25):
                if clear_at(lyr, n, ax, ay, bx, by, cand * 0.5):
                    t.SetWidth(pcbnew.FromMM(cand))
                    obs[lyr][k] = ("seg", n, ax, ay, bx, by, cand * 0.5, t)
                    break


def add_bcu_5v_cart_pour(board: pcbnew.BOARD, bx0: float, by0: float, bx1: float, by1: float, corner_r: float = 3.0):
    net = board.FindNet("+5V_CART")
    if net is None:
        return
    m = 0.85
    c = corner_r
    poly_pts = [
        (bx0 + c, by0 + m),
        (bx1 - c, by0 + m),
        (bx1 - m, by0 + c),
        (bx1 - m, by1 - c),
        (bx1 - c, by1 - m),
        (bx0 + c, by1 - m),
        (bx0 + m, by1 - c),
        (bx0 + m, by0 + c),
    ]
    zone = pcbnew.ZONE(board)
    zone.SetLayer(pcbnew.B_Cu)
    zone.SetNet(net)
    zone.SetLocalClearance(pcbnew.FromMM(0.22))
    zone.SetMinThickness(pcbnew.FromMM(0.30))
    zone.SetThermalReliefGap(pcbnew.FromMM(0.25))
    zone.SetThermalReliefSpokeWidth(pcbnew.FromMM(0.40))
    zone.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
    outline = zone.Outline()
    outline.NewOutline()
    for px, py in poly_pts:
        outline.Append(pcbnew.FromMM(px), pcbnew.FromMM(py))
    board.Add(zone)
