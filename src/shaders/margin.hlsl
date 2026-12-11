// Over an enlarged window (dest: its output pixels; source: its game surface pixels), restores the output as it was
// before any window was drawn (backdrop: the view, already filtered to the output) outside the window's shape
// (memory_texture: window coverage) and outside its own place, where the view shows the window at native size. to_game
// maps an output pixel center to the game surface: game = position * to_game.x - to_game.yz.
Texture2D<float4> backdrop : register(t0);
Texture2D<float4> shape : register(t1);
cbuffer Margins : register(b0) { int4 dest; int4 source; float4 to_game; };
float4 vertex_main(uint id : SV_VertexID) : SV_Position {
    float2 corner = float2((id << 1) & 2, id & 2);
    return float4(corner * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 pixel_main(float4 position : SV_Position) : SV_Target {
    int2 pixel = int2(position.xy);
    int2 size = source.zw - source.xy;
    int2 texel = clamp(int2((float2(pixel - dest.xy) + 0.5) * float2(size) / float2(dest.zw - dest.xy)), int2(0, 0), size - 1);
    if (shape.Load(int3(source.xy + texel, 0)).a > 0.5) discard;
    float2 view = position.xy * to_game.x - to_game.yz;
    if (all(view >= float2(source.xy)) && all(view < float2(source.zw))) discard;
    return float4(backdrop.Load(int3(pixel, 0)).rgb, 1);
}
