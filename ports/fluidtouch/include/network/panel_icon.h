#pragma once

// A C-shaped cut around a V-bit. All details align to the 16 px tab grid.
inline constexpr char panelIcon[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32" width="32" height="32">
<rect width="32" height="32" rx="7" fill="#081925"/>
<path d="M26 9 A12 12 0 1 0 26 23" fill="none" stroke="#48e1d0" stroke-width="4" stroke-linecap="round"/>
<path d="M12 10h9v7l-4.5 6-4.5-6z" fill="#ffb84a"/>
<path d="M12 10h9v4h-9z" fill="#fff"/>
</svg>)svg";
