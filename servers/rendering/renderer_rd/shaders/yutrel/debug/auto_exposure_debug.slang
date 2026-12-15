import common;

struct DebugParams {
	float2 origin;
	float2 size;
	float min_ev;
	float max_ev;
	float compensation;
	float low_percent;
	float high_percent;
	uint auto_enabled;
	uint output_linear;
};

[[vk::push_constant]] ConstantBuffer<DebugParams> params;
[[vk::binding(0, 0)]] StructuredBuffer<uint> histogram;
[[vk::binding(1, 0)]] Texture2D<float2> exposure_tex;

[shader("vertex")]
float4 vertex_main(uint vertex_id : SV_VulkanVertexID) : SV_Position
{
	return fullscreen_position(vertex_id);
}

// 3x5 bitmapped glyph helper (bit 14 = top-left, bit 0 = bottom-right).
uint glyph_bits(int ch)
{
	switch (ch)
	{
		case 0: return 0x7B6Fu; // '0'
		case 1: return 0x2492u; // '1'
		case 2: return 0x73E7u; // '2'
		case 3: return 0x73CFu; // '3'
		case 4: return 0x5BC9u; // '4'
		case 5: return 0x79CFu; // '5'
		case 6: return 0x79EFu; // '6'
		case 7: return 0x7249u; // '7'
		case 8: return 0x7BEFu; // '8'
		case 9: return 0x7BCFu; // '9'
		case 10: return 0x79E7u; // 'E'
		case 11: return 0x5B6Au; // 'V'
		case 12: return 0x5AADu; // 'X'
		case 13: return 0x05D0u; // '+'
		case 14: return 0x01C0u; // '-'
		case 15: return 0x0002u; // '.'
		case 16: return 0x7B6Fu; // 'O'
		case 17: return 0x79E4u; // 'F'
		case 18: return 0x7927u; // 'C'
		case 19: return 0x4927u; // 'L'
		case 20: return 0x2BEDu; // 'A'
		case 21: return 0x5FEDu; // 'M'
		case 22: return 0x7BE4u; // 'P'
		case 23: return 0x5BADu; // 'K'
		default: return 0u;
	}
}

bool sample_glyph(int ch, int2 cell)
{
	if (cell.x < 0 || cell.x >= 3 || cell.y < 0 || cell.y >= 5)
		return false;
	uint bits = glyph_bits(ch);
	uint bit = uint((4 - cell.y) * 3 + (2 - cell.x));
	return ((bits >> bit) & 1u) != 0u;
}

bool draw_char(int2 p, int2 pos, int scale, int ch)
{
	int2 rel = p - pos;
	if (rel.x < 0 || rel.y < 0)
		return false;
	return sample_glyph(ch, rel / scale);
}

// Draws signed fixed-point value with 2 decimal places (e.g. "+1.25", "-0.40"). Returns next x.
bool draw_signed_f2(int2 p, inout int x, int y, int scale, float val)
{
	int step = 4 * scale;
	bool hit = false;
	bool neg = val < 0.0;
	hit |= draw_char(p, int2(x, y), scale, neg ? 14 : 13);
	x += step;
	int scaled = int(round(min(abs(val), 99.99) * 100.0));
	int whole = scaled / 100;
	int frac = scaled % 100;
	if (whole >= 10)
	{
		hit |= draw_char(p, int2(x, y), scale, whole / 10);
		x += step;
	}
	hit |= draw_char(p, int2(x, y), scale, whole % 10);
	x += step;
	hit |= draw_char(p, int2(x, y), scale, 15);
	x += 3 * scale;
	hit |= draw_char(p, int2(x, y), scale, frac / 10);
	x += step;
	hit |= draw_char(p, int2(x, y), scale, frac % 10);
	x += step;
	return hit;
}

bool draw_unsigned_f2(int2 p, inout int x, int y, int scale, float val)
{
	int step = 4 * scale;
	bool hit = false;
	int scaled = int(round(min(max(val, 0.0), 99.99) * 100.0));
	int whole = scaled / 100;
	int frac = scaled % 100;
	if (whole >= 10)
	{
		hit |= draw_char(p, int2(x, y), scale, whole / 10);
		x += step;
	}
	hit |= draw_char(p, int2(x, y), scale, whole % 10);
	x += step;
	hit |= draw_char(p, int2(x, y), scale, 15);
	x += 3 * scale;
	hit |= draw_char(p, int2(x, y), scale, frac / 10);
	x += step;
	hit |= draw_char(p, int2(x, y), scale, frac % 10);
	x += step;
	return hit;
}

float3 srgb_to_output(float3 srgb)
{
	return params.output_linear != 0 ? pow(max(srgb, 0.0), 2.2) : srgb;
}

[shader("fragment")]
float4 fragment_main(float4 position : SV_Position) : SV_Target0
{
	float2 local = position.xy - params.origin;
	float2 size = max(params.size, float2(1.0, 1.0));
	float2 uv = local / size;
	int2 px = int2(local);
	int2 isize = int2(size);

	float3 col = float3(0.05, 0.06, 0.08);
	float alpha = 0.84;

	// Outer 1px border.
	if (px.x == 0 || px.y == 0 || px.x >= isize.x - 1 || px.y >= isize.y - 1)
		return float4(srgb_to_output(float3(0.32, 0.38, 0.48)), 0.95);

	float2 exp_data = exposure_tex.Load(int3(0, 0, 0));
	float mult = exp_data.r;
	float ev = exp_data.g;
	float ev_lo = min(params.min_ev, params.max_ev);
	float ev_hi = max(params.min_ev, params.max_ev);
	bool clamped = params.auto_enabled != 0 && (ev <= ev_lo + 0.015 || ev >= ev_hi - 0.015);

	// Header numeric readout ("EV +0.42  1.34X" + right-aligned "CLAMP" / "OK" / "OFF").
	int scale = (isize.x >= 260 && isize.y >= 110) ? max(2, int(round(size.y / 80.0))) : 1;
	int step = 4 * scale;
	int pad_x = max(6, int(round(size.x * 0.03)));
	int header_y = max(5, int(round(size.y * 0.07)));
	if (px.y >= header_y && px.y < header_y + 5 * scale)
	{
		int x = pad_x;
		bool txt = false;
		txt |= draw_char(px, int2(x, header_y), scale, 10); x += step; // E
		txt |= draw_char(px, int2(x, header_y), scale, 11); x += step + 2 * scale; // V
		if (params.auto_enabled != 0)
		{
			txt |= draw_signed_f2(px, x, header_y, scale, ev);
			x += 3 * scale;
			txt |= draw_unsigned_f2(px, x, header_y, scale, mult);
			txt |= draw_char(px, int2(x, header_y), scale, 12); // X
		}
		else
		{
			txt |= draw_char(px, int2(x, header_y), scale, 16); x += step; // O
			txt |= draw_char(px, int2(x, header_y), scale, 17); x += step; // F
			txt |= draw_char(px, int2(x, header_y), scale, 17); // F
		}
		if (txt)
		{
			float3 tcol = params.auto_enabled == 0 ? float3(0.65, 0.70, 0.78)
					: (clamped ? float3(1.0, 0.56, 0.24) : float3(0.45, 0.95, 0.58));
			return float4(srgb_to_output(tcol), 0.98);
		}

		// Right-aligned status badge ("CLAMP" or "OK" when enabled).
		if (params.auto_enabled != 0)
		{
			bool badge = false;
			if (clamped)
			{
				int bx = isize.x - pad_x - 5 * step;
				badge |= draw_char(px, int2(bx, header_y), scale, 18); bx += step; // C
				badge |= draw_char(px, int2(bx, header_y), scale, 19); bx += step; // L
				badge |= draw_char(px, int2(bx, header_y), scale, 20); bx += step; // A
				badge |= draw_char(px, int2(bx, header_y), scale, 21); bx += step; // M
				badge |= draw_char(px, int2(bx, header_y), scale, 22); // P
			}
			else
			{
				int bx = isize.x - pad_x - 2 * step;
				badge |= draw_char(px, int2(bx, header_y), scale, 16); bx += step; // O
				badge |= draw_char(px, int2(bx, header_y), scale, 23); // K
			}
			if (badge)
			{
				float3 bcol = clamped ? float3(1.0, 0.45, 0.22) : float3(0.38, 0.90, 0.52);
				return float4(srgb_to_output(bcol), 0.98);
			}
		}
	}

	// Main histogram plot region.
	float2 plot_min = float2(0.03, 0.24);
	float2 plot_max = float2(0.97, 0.86);
	if (all(uv >= plot_min) && all(uv <= plot_max))
	{
		float2 puv = (uv - plot_min) / (plot_max - plot_min);
		col = float3(0.08, 0.095, 0.125);

		// Subtle vertical EV grid lines at -8, -4, 0, +4, +8 EV (log2 luminance axis [-12, +12]).
		float luma_ev_x = -12.0 + puv.x * 24.0;
		float px_ev = 24.0 / max((plot_max.x - plot_min.x) * size.x, 1.0);
		for (int g = -8; g <= 8; g += 4)
		{
			if (abs(luma_ev_x - float(g)) < px_ev * 0.65)
				col = g == 0 ? float3(0.24, 0.28, 0.34) : float3(0.15, 0.17, 0.21);
		}

		// Accumulate histogram stats & active [low_percent, high_percent] window.
		float total = 0.0;
		uint max_count = 1u;
		for (uint i = 1u; i < 256u; ++i)
		{
			uint w = histogram[i];
			total += float(w);
			max_count = max(max_count, w);
		}
		float p0 = clamp(params.low_percent, 0.0, 99.0) * 0.01;
		float p1 = clamp(params.high_percent, 1.0, 100.0) * 0.01;
		float lo_frac = min(min(p0, p1), 0.99);
		float hi_frac = min(max(max(p0, p1), lo_frac + 0.01), 1.0);
		float lo = total * lo_frac;
		float hi = total * hi_frac;

		uint cur_bin = uint(clamp(floor(puv.x * 255.0) + 1.0, 1.0, 255.0));
		float cum = 0.0;
		float weighted_sum = 0.0;
		bool cur_in_window = false;
		for (uint i = 1u; i < 256u; ++i)
		{
			float w = float(histogram[i]);
			float prev = cum;
			cum += w;
			float overlap = max(0.0, min(cum, hi) - max(prev, lo));
			weighted_sum += float(i) * overlap;
			if (i == cur_bin && overlap > 0.0)
				cur_in_window = true;
		}

		// Draw allowed luminance band implied by [min_ev, max_ev] clamp bounds.
		float key_ev = log2(0.18) + params.compensation;
		float rail_lo_luma = key_ev - ev_hi;
		float rail_hi_luma = key_ev - ev_lo;
		if (luma_ev_x >= rail_lo_luma && luma_ev_x <= rail_hi_luma)
			col += float3(0.02, 0.035, 0.025);

		// Draw histogram bar (sqrt-compressed height so low tails remain visible).
		float bar_h = sqrt(float(histogram[cur_bin]) / float(max_count));
		float y_from_bottom = 1.0 - puv.y;
		if (y_from_bottom <= bar_h)
			col = cur_in_window ? float3(0.24, 0.74, 0.94) : float3(0.30, 0.35, 0.42);

		// Red EV clamp rails.
		if (abs(luma_ev_x - rail_lo_luma) < px_ev * 0.85 || abs(luma_ev_x - rail_hi_luma) < px_ev * 0.85)
			col = lerp(col, float3(0.95, 0.30, 0.26), 0.8);

		// Yellow metered average log2 luminance marker.
		if (total > 0.0)
		{
			float avg_bin = weighted_sum / max(hi - lo, 1e-4);
			float avg_luma_ev = -12.0 + (avg_bin - 1.0) * (24.0 / 254.0);
			if (abs(luma_ev_x - avg_luma_ev) < px_ev * 1.1)
				col = float3(1.0, 0.86, 0.24);
		}

		// Green (or orange-red if clamped) adapted exposure target line.
		if (params.auto_enabled != 0)
		{
			float adapted_luma_ev = key_ev - ev;
			if (abs(luma_ev_x - adapted_luma_ev) < px_ev * 1.25)
				col = clamped ? float3(1.0, 0.45, 0.20) : float3(0.32, 0.96, 0.50);
		}
		return float4(srgb_to_output(col), 0.92);
	}

	// Bottom EV clamp gauge bar.
	float2 bar_min = float2(0.03, 0.90);
	float2 bar_max = float2(0.97, 0.95);
	if (all(uv >= bar_min) && all(uv <= bar_max))
	{
		float bx = (uv.x - bar_min.x) / (bar_max.x - bar_min.x);
		col = float3(0.14, 0.16, 0.20);
		if (params.auto_enabled != 0)
		{
			float t = ev_hi > ev_lo + 1e-4 ? saturate((ev - ev_lo) / (ev_hi - ev_lo)) : 0.5;
			if (bx <= t)
				col = clamped ? float3(0.95, 0.45, 0.20) : float3(0.30, 0.85, 0.48);
			float zero_t = ev_hi > ev_lo + 1e-4 ? (0.0 - ev_lo) / (ev_hi - ev_lo) : -1.0;
			if (zero_t >= 0.0 && zero_t <= 1.0 && abs(bx - zero_t) < 0.006)
				col = float3(0.95, 0.95, 0.95);
		}
		return float4(srgb_to_output(col), 0.94);
	}

	return float4(srgb_to_output(col), alpha);
}
